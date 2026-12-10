#pragma once
#include <ArduinoJson.h>
#include <PersistableStore.h>

#include <cstdint>
#include <string>

// Door-mode configuration (doorsign fork). Stored on the SD card like the other
// credential stores; the device token is obfuscated with the device key.
class DoorModeStore : public PersistableStore<DoorModeStore> {
 public:
  enum Orientation : uint8_t { PORTRAIT = 0, PORTRAIT_INVERTED = 1, ORIENTATION_COUNT };

  static constexpr uint8_t DEFAULT_START_HOUR = 7;
  static constexpr uint8_t DEFAULT_END_HOUR = 19;
  static constexpr uint16_t DEFAULT_PORT = 8765;

  static const char* getFilePath() { return "/.crosspoint/door.json"; }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);

  const std::string& getOfficeSsid() const { return officeSsid; }
  const std::string& getServerAddress() const { return serverAddress; }
  const std::string& getToken() const { return token; }
  uint8_t getStartHour() const { return startHour; }
  uint8_t getEndHour() const { return endHour; }
  uint8_t getOrientation() const { return orientation; }

  void setOfficeSsid(const std::string& ssid);
  void setServerAddress(const std::string& address);
  void setToken(const std::string& value);
  void setStartHour(uint8_t hour);
  void setEndHour(uint8_t hour);
  void setOrientation(uint8_t value);

  // Door mode stays off until network, server and token are set and the
  // working hours form a non-empty window.
  bool isConfigured() const;

  // Splits "host" or "host:port" into its parts; false for an empty or invalid address.
  bool parseServerAddress(std::string& host, uint16_t& port) const;

 private:
  std::string officeSsid;
  std::string serverAddress;
  std::string token;
  uint8_t startHour = DEFAULT_START_HOUR;
  uint8_t endHour = DEFAULT_END_HOUR;
  uint8_t orientation = PORTRAIT;

  DoorModeStore() = default;
  ~DoorModeStore() = default;
  friend class PersistableStore<DoorModeStore>;
};

#define DOOR_STORE DoorModeStore::getInstance()
