#include "DoorMode.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <BatteryMonitor.h>
#include <BlePageTurner.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <PowerManager.h>
#include <TrustedTime.h>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <driver/gpio.h>
#include <esp_pm.h>
#include <esp_sleep.h>
#include <esp_wifi.h>
#include <sdkconfig.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <string>

#include "CrossPointState.h"
#include "WifiCredentialStore.h"
#include "activities/RenderLock.h"
#include "doormode/DoorModeStore.h"
#include "fontIds.h"

extern GfxRenderer renderer;

namespace doormode {
namespace {

enum class Outcome : uint8_t { ResumeReading, NormalSleep, ScheduledSleep };

struct SessionResult {
  Outcome outcome = Outcome::NormalSleep;
  uint32_t sleepSeconds = 0;
};

constexpr int FRAME_WIDTH = 480;
constexpr int FRAME_HEIGHT = 800;
constexpr size_t FRAME_BYTES = FRAME_WIDTH * FRAME_HEIGHT / 8;  // 48,000
constexpr uint16_t MIN_BATTERY_PERCENT = 20;
constexpr uint16_t SCAN_MS_PER_CHANNEL = 80;
constexpr uint32_t BLE_STOP_TIMEOUT_MS = 2000;
constexpr uint32_t JOIN_TIMEOUT_MS = 15000;
constexpr uint8_t LISTEN_INTERVAL = 3;
constexpr unsigned long EXIT_HOLD_MS = 1000;
constexpr unsigned long OFFICE_LOST_MS = 2UL * 60UL * 1000UL;
constexpr unsigned long BATTERY_INTERVAL_MS = 5UL * 60UL * 1000UL;
constexpr unsigned long RECONNECT_MIN_MS = 5000;
constexpr unsigned long RECONNECT_MAX_MS = 60000;
constexpr unsigned long LOOP_DELAY_MS = 50;
// The RTC runs on the internal RC oscillator and drifts over long sleeps. Waking
// early is harmless (the server sends the reader back to sleep), so cap each sleep.
constexpr uint32_t MAX_SLEEP_SECONDS = 3UL * 60UL * 60UL;

// Survive deep sleep: set while a door session sleeps on the server's instruction.
// wakeAt uses the system clock, which keeps counting through deep sleep even when
// its absolute value is not synchronized.
RTC_DATA_ATTR bool scheduledSleepPending = false;
RTC_DATA_ATTR int64_t scheduledWakeAt = 0;

// Set when the caller continues to normal sleep after a session ended, so that
// sleep does not start a new session.
bool skipNextEntry = false;

WebSocketsClient ws;

struct Session {
  bool resume = false;
  bool connectedOnce = false;
  bool connected = false;
  size_t frameOffset = 0;
  bool frameReady = false;
  bool sleepRequested = false;
  uint32_t sleepSeconds = 0;
  bool batteryLow = false;
  unsigned long reconnectMs = RECONNECT_MIN_MS;
  unsigned long lastBatteryMs = 0;
};
Session session;

const BatteryMonitor& battery() {
  static const BatteryMonitor monitor;
  return monitor;
}

bool batteryAllowsEntry() {
  uint16_t percent = 0;
  if (!battery().readPercentageChecked(percent)) return true;  // unknown is not low
  return percent >= MIN_BATTERY_PERCENT;
}

// The clock is current after an SNTP sync since the last power-off. On battery
// the X4 powers off in normal sleep, so a cold boot only restores the last
// persisted time, which can be hours behind.
bool clockIsCurrent() { return trustedtime::syncedSincePowerOn(); }

// Mon-Fri inside [start, end). Without a current clock the server decides
// (it sends a sleep instruction outside working hours).
bool insideWorkingHours() {
  const int64_t now = trustedtime::trustedNow();
  const bool current = now != 0 && clockIsCurrent();
  const time_t t = static_cast<time_t>(now);
  struct tm local{};
  localtime_r(&t, &local);
  LOG_INF("DOOR", "clock %s, local %02d:%02d weekday %d", current ? "current" : "not current", local.tm_hour,
          local.tm_min, local.tm_wday);
  if (!current) return true;
  if (local.tm_wday == 0 || local.tm_wday == 6) return false;
  return local.tm_hour >= DOOR_STORE.getStartHour() && local.tm_hour < DOOR_STORE.getEndHour();
}

bool officeNetworkInRange(const std::string& ssid) {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  const int16_t count = WiFi.scanNetworks(false, true, false, SCAN_MS_PER_CHANNEL);
  bool found = false;
  for (int16_t i = 0; i < count && !found; i++) {
    found = WiFi.SSID(i) == ssid.c_str();
  }
  WiFi.scanDelete();
  if (!found) WiFi.mode(WIFI_OFF);
  return found;
}

// Cheap checks first; the Bluetooth stop and the Wi-Fi scan only run when they pass.
bool shouldEnter() {
  if (skipNextEntry) {
    skipNextEntry = false;
    return false;
  }
  // X4 only: on the X3, GPIO13 is the SD card rail, which light sleep would float.
  if (gpio.deviceIsX3() || !DOOR_STORE.isConfigured()) return false;
  // Sleeping out of a Wi-Fi screen (File Transfer, OPDS): resuming that screen
  // after a session would find its connection gone.
  if (WiFi.getMode() != WIFI_MODE_NULL) return false;
  if (!batteryAllowsEntry()) {
    LOG_INF("DOOR", "battery below %u%%, not entering door mode", MIN_BATTERY_PERCENT);
    return false;
  }
  if (!insideWorkingHours()) return false;
  if (!WIFI_STORE.hasSavedCredential(DOOR_STORE.getOfficeSsid())) {
    WIFI_STORE.loadFromFile();
    if (!WIFI_STORE.hasSavedCredential(DOOR_STORE.getOfficeSsid())) return false;
  }
  // Bluetooth must be off before Wi-Fi starts (shared radio, heap, and its PM
  // locks would block light sleep). tick() restarts it after we return to reading.
  if (!bleturner::stopNow(BLE_STOP_TIMEOUT_MS)) {
    LOG_ERR("DOOR", "Bluetooth did not stop, not entering door mode");
    return false;
  }
  const bool inRange = officeNetworkInRange(DOOR_STORE.getOfficeSsid());
  LOG_INF("DOOR", "office network %s", inRange ? "in range: entering door mode" : "not in range");
  return inRange;
}

void waitForPowerRelease() {
  do {
    gpio.update();
    delay(20);
  } while (gpio.isPressed(HalGPIO::BTN_POWER));
}

// Light sleep and deep sleep isolate GPIOs: on the X4 the battery latch would
// float and cut power, so hold it while door mode sleeps.
void holdBatteryLatch(const bool hold) {
  const int8_t latch = BoardConfig::ACTIVE.power.latch0;
  if (latch < 0) return;
  const auto pin = static_cast<gpio_num_t>(latch);
  if (hold) {
    gpio_hold_en(pin);
  } else {
    gpio_hold_dis(pin);
  }
}

void configurePowerSaving(const bool doorMode, const int normalMhz) {
#if CONFIG_PM_ENABLE
  esp_pm_config_t pm = {};
  pm.max_freq_mhz = doorMode ? 80 : normalMhz;
  pm.min_freq_mhz = doorMode ? 40 : normalMhz;
  pm.light_sleep_enable = doorMode;
  const esp_err_t err = esp_pm_configure(&pm);
  if (err != ESP_OK) LOG_ERR("DOOR", "esp_pm_configure failed: %s", esp_err_to_name(err));
#else
  (void)doorMode;
  (void)normalMhz;
#endif
}

bool joinOfficeNetwork() {
  const auto cred = WIFI_STORE.findCredential(DOOR_STORE.getOfficeSsid());
  if (!cred) {
    LOG_ERR("DOOR", "office network is not a saved network");
    return false;
  }
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(cred->ssid.c_str(), cred->password.c_str());
  const unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < JOIN_TIMEOUT_MS) delay(100);
  if (WiFi.status() != WL_CONNECTED) return false;

  // The listen interval only applies on association, so rejoin once with it.
  wifi_config_t cfg;
  esp_wifi_get_config(WIFI_IF_STA, &cfg);
  cfg.sta.listen_interval = LISTEN_INTERVAL;
  esp_wifi_set_config(WIFI_IF_STA, &cfg);
  esp_wifi_disconnect();
  esp_wifi_connect();
  const unsigned long rejoin = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - rejoin < JOIN_TIMEOUT_MS) delay(100);
  esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
  trustedtime::startSync();
  LOG_INF("DOOR", "joined %s, rssi %d", cred->ssid.c_str(), WiFi.RSSI());
  return WiFi.status() == WL_CONNECTED;
}

void showMessage(const char* line) {
  renderer.clearScreen();
  renderer.drawCenteredText(UI_12_FONT_ID, FRAME_HEIGHT / 2, line);
  display.displayBuffer(HalDisplay::FULL_REFRESH, true);
}

// Copies part of a portrait frame (1 = black, MSB first) into the framebuffer.
// Most of a door screen is white, so all-white bytes are skipped; the renderer
// maps portrait coordinates onto the native panel for the chosen orientation.
void drawFrameChunk(const uint8_t* data, const size_t len) {
  for (size_t i = 0; i < len && session.frameOffset < FRAME_BYTES; i++, session.frameOffset++) {
    const uint8_t bits = data[i];
    if (bits == 0) continue;
    const int pixel = static_cast<int>(session.frameOffset) * 8;
    const int y = pixel / FRAME_WIDTH;
    const int x0 = pixel % FRAME_WIDTH;
    for (int bit = 0; bit < 8; bit++) {
      if (bits & (0x80 >> bit)) renderer.drawPixel(x0 + bit, y, true);
    }
  }
}

// Reads the battery; reports it when connected. Runs on its own timer so a
// session also ends below the floor while the server is unreachable.
void checkBattery() {
  uint16_t percent = 0;
  const bool known = battery().readPercentageChecked(percent);
  session.lastBatteryMs = millis();
  if (known && percent < MIN_BATTERY_PERCENT) session.batteryLow = true;
  if (!session.connected) return;
  const uint16_t mv = battery().readMillivolts();
  char msg[80];
  if (known) {
    snprintf(msg, sizeof(msg), "{\"type\":\"battery\",\"percent\":%u,\"mv\":%u}", percent, mv);
  } else {
    snprintf(msg, sizeof(msg), "{\"type\":\"battery\",\"percent\":null,\"mv\":%u}", mv);
  }
  ws.sendTXT(msg);
}

// {"type":"sleep","seconds":N,"until":epoch}: seconds is relative and works with
// an unsynchronized clock; until is the fallback for older servers.
void handleText(const uint8_t* payload, const size_t length) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) return;
  const char* type = doc["type"] | "";
  if (strcmp(type, "sleep") != 0) return;
  int64_t seconds = doc["seconds"] | static_cast<int64_t>(-1);
  if (seconds < 0) {
    const int64_t until = doc["until"] | static_cast<int64_t>(0);
    seconds = until - static_cast<int64_t>(time(nullptr));
  }
  if (seconds <= 0) return;
  session.sleepSeconds = static_cast<uint32_t>(std::min<int64_t>(seconds, MAX_SLEEP_SECONDS));
  session.sleepRequested = true;
}

void onEvent(const WStype_t type, uint8_t* payload, const size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      LOG_INF("DOOR", "connected to status server");
      session.connected = true;
      session.connectedOnce = true;
      session.reconnectMs = RECONNECT_MIN_MS;
      ws.setReconnectInterval(session.reconnectMs);
      checkBattery();
      break;
    case WStype_DISCONNECTED:
      if (session.connected) LOG_INF("DOOR", "disconnected from status server");
      session.connected = false;
      session.reconnectMs = std::min(session.reconnectMs * 2, RECONNECT_MAX_MS);
      ws.setReconnectInterval(session.reconnectMs);
      break;
    case WStype_BIN:
    case WStype_FRAGMENT_BIN_START:
      session.frameOffset = 0;
      renderer.clearScreen();
      drawFrameChunk(payload, length);
      session.frameReady = type == WStype_BIN;
      break;
    case WStype_FRAGMENT:
      drawFrameChunk(payload, length);
      break;
    case WStype_FRAGMENT_FIN:
      drawFrameChunk(payload, length);
      session.frameReady = session.frameOffset == FRAME_BYTES;
      break;
    case WStype_TEXT:
      handleText(payload, length);
      break;
    default:
      break;
  }
}

void beginLink(const bool resume) {
  std::string host;
  uint16_t port = 0;
  DOOR_STORE.parseServerAddress(host, port);
  static std::string authHeader;
  authHeader = "Authorization: Bearer " + DOOR_STORE.getToken();
  ws.begin(host.c_str(), port, resume ? "/reader?session=resume" : "/reader?session=new");
  ws.setExtraHeaders(authHeader.c_str());
  ws.setReconnectInterval(session.reconnectMs);
  ws.enableHeartbeat(60000, 30000, 2);
  ws.onEvent(onEvent);
}

// Runs until one of the outcomes. Holds the render lock for the whole session.
SessionResult runSession(const bool resume) {
  RenderLock lock;
  waitForPowerRelease();

  const int normalMhz = getCpuFrequencyMhz();
  const auto previousOrientation = renderer.getOrientation();
  renderer.setOrientation(DOOR_STORE.getOrientation() == DoorModeStore::PORTRAIT_INVERTED
                              ? GfxRenderer::PortraitInverted
                              : GfxRenderer::Portrait);
  session = Session{};
  session.resume = resume;
  if (!resume) showMessage(tr(STR_DOOR_CONNECTING));

  holdBatteryLatch(true);
  configurePowerSaving(true, normalMhz);

  SessionResult result;
  unsigned long officeLostSince = 0;
  bool linkStarted = false;
  if (joinOfficeNetwork()) {
    beginLink(resume);
    linkStarted = true;
  } else {
    officeLostSince = millis();
  }

  for (;;) {
    gpio.update();
    if (gpio.isPressed(HalGPIO::BTN_POWER) && gpio.getPowerButtonHeldTime() >= EXIT_HOLD_MS) {
      LOG_INF("DOOR", "power held: leaving door mode");
      result.outcome = Outcome::ResumeReading;
      break;
    }

    if (WiFi.status() == WL_CONNECTED) {
      officeLostSince = 0;
      if (!linkStarted) {
        beginLink(resume);
        linkStarted = true;
      }
    } else if (officeLostSince == 0) {
      officeLostSince = millis();
    } else if (millis() - officeLostSince >= OFFICE_LOST_MS) {
      LOG_INF("DOOR", "office network lost: leaving door mode");
      result.outcome = Outcome::NormalSleep;
      break;
    }

    if (linkStarted) {
      ws.loop();
      // Reconnects after the first connection continue this session.
      if (!session.connected && session.connectedOnce && !session.resume) {
        session.resume = true;
        ws.disconnect();
        beginLink(true);
      }
    }

    if (session.frameReady) {
      session.frameReady = false;
      display.displayBuffer(HalDisplay::FULL_REFRESH, true);
      LOG_INF("DOOR", "screen updated");
    }
    if (millis() - session.lastBatteryMs >= BATTERY_INTERVAL_MS) checkBattery();
    if (session.batteryLow) {
      LOG_INF("DOOR", "battery below %u%%: leaving door mode", MIN_BATTERY_PERCENT);
      result.outcome = Outcome::NormalSleep;
      break;
    }
    if (session.sleepRequested) {
      result.outcome = Outcome::ScheduledSleep;
      result.sleepSeconds = session.sleepSeconds;
      break;
    }
    delay(LOOP_DELAY_MS);
  }

  if (linkStarted) ws.disconnect();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  configurePowerSaving(false, normalMhz);
  if (result.outcome != Outcome::ScheduledSleep) holdBatteryLatch(false);
  renderer.setOrientation(previousOrientation);
  waitForPowerRelease();
  return result;
}

// Deep-sleeps with the door screen retained until the timer or the power button
// wakes the reader. Mirrors HalPowerManager::startDeepSleep() except that the
// battery latch stays held (startDeepSleep drives it LOW, a power-off on the X4)
// and the RTC timer is armed.
[[noreturn]] void sleepFor(const uint32_t seconds, const bool displayReady) {
  LOG_INF("DOOR", "sleeping %lu s", static_cast<unsigned long>(seconds));
  scheduledSleepPending = true;
  scheduledWakeAt = static_cast<int64_t>(time(nullptr)) + seconds;
  trustedtime::note();
  APP_STATE.saveToFile();
  halTiltSensor.deepSleep();
  if (displayReady) display.deepSleep();
  Storage.prepareForDeepSleep();
  holdBatteryLatch(true);
  freeink::PowerManager::powerDownRailsForSleep();
  esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(seconds) * 1000000ULL);
  freeink::PowerManager::armPowerButtonWakeup();
  logSerial.end();
  freeink::PowerManager::deepSleep();
}

// Handles a session result: true = back to reading, false = normal sleep.
bool finishSession(const SessionResult& result) {
  switch (result.outcome) {
    case Outcome::ScheduledSleep:
      sleepFor(result.sleepSeconds, true);
    case Outcome::ResumeReading:
      return true;
    case Outcome::NormalSleep:
    default:
      return false;
  }
}

}  // namespace

bool runIfAtOffice() {
  if (!shouldEnter()) return false;
  return finishSession(runSession(false));
}

bool resumeAfterScheduledWake() {
  const bool pending = scheduledSleepPending;
  scheduledSleepPending = false;
  if (!pending || esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_TIMER) return false;
  if (finishSession(runSession(true))) return false;
  skipNextEntry = true;
  return true;
}

bool continuingAfterSession() { return skipNextEntry; }

void returnToScheduledSleepIfPending() {
  if (!scheduledSleepPending) return;
  const int64_t remaining = scheduledWakeAt - static_cast<int64_t>(time(nullptr));
  sleepFor(remaining > 0 ? static_cast<uint32_t>(remaining) : 1, false);
}

}  // namespace doormode
