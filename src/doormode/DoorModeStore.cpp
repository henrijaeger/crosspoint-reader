#include "DoorModeStore.h"

#include <ObfuscationUtils.h>

#include <cstdlib>

namespace {
constexpr size_t MAX_TEXT_LENGTH = 64;
constexpr uint8_t HOURS_PER_DAY = 24;

std::string clipped(const std::string& value) {
  return value.size() > MAX_TEXT_LENGTH ? value.substr(0, MAX_TEXT_LENGTH) : value;
}
}  // namespace

void DoorModeStore::toJson(JsonDocument& doc) const {
  doc["officeSsid"] = officeSsid;
  doc["serverAddress"] = serverAddress;
  doc["token_obf"] = obfuscation::obfuscateToBase64(token);
  doc["startHour"] = startHour;
  doc["endHour"] = endHour;
  doc["orientation"] = orientation;
}

bool DoorModeStore::fromJson(JsonVariantConst doc) {
  setOfficeSsid(doc["officeSsid"] | "");
  setServerAddress(doc["serverAddress"] | "");
  bool ok = false;
  bool tooLong = false;
  const std::string decoded = obfuscation::deobfuscateFromBase64(doc["token_obf"] | "", MAX_TEXT_LENGTH, &ok, &tooLong);
  // A token bound to another device (SD card moved) decodes to garbage: drop it.
  token = (ok && !tooLong) ? decoded : "";
  setStartHour(doc["startHour"] | DEFAULT_START_HOUR);
  setEndHour(doc["endHour"] | DEFAULT_END_HOUR);
  setOrientation(doc["orientation"] | static_cast<uint8_t>(PORTRAIT));
  return true;
}

void DoorModeStore::setOfficeSsid(const std::string& ssid) { officeSsid = clipped(ssid); }

void DoorModeStore::setServerAddress(const std::string& address) { serverAddress = clipped(address); }

void DoorModeStore::setToken(const std::string& value) { token = clipped(value); }

void DoorModeStore::setStartHour(const uint8_t hour) { startHour = hour < HOURS_PER_DAY ? hour : DEFAULT_START_HOUR; }

void DoorModeStore::setEndHour(const uint8_t hour) { endHour = hour < HOURS_PER_DAY ? hour : DEFAULT_END_HOUR; }

void DoorModeStore::setOrientation(const uint8_t value) {
  orientation = value < ORIENTATION_COUNT ? value : static_cast<uint8_t>(PORTRAIT);
}

bool DoorModeStore::isConfigured() const {
  std::string host;
  uint16_t port = 0;
  return !officeSsid.empty() && !token.empty() && parseServerAddress(host, port) && startHour < endHour;
}

bool DoorModeStore::parseServerAddress(std::string& host, uint16_t& port) const {
  const size_t colon = serverAddress.rfind(':');
  if (colon == std::string::npos) {
    host = serverAddress;
    port = DEFAULT_PORT;
    return !host.empty();
  }
  host = serverAddress.substr(0, colon);
  const std::string portText = serverAddress.substr(colon + 1);
  char* end = nullptr;
  const long value = std::strtol(portText.c_str(), &end, 10);
  if (host.empty() || portText.empty() || *end != '\0' || value <= 0 || value > 65535) return false;
  port = static_cast<uint16_t>(value);
  return true;
}
