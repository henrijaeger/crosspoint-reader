#include "DoorModeSettings.h"

#include <cstdio>
#include <functional>
#include <string>
#include <utility>

#include "doormode/DoorModeStore.h"

namespace doormode {
namespace {

// Hour picker for the working hours: 24 runtime labels "00:00".."23:00".
SettingInfo hourSetting(StrId nameId, std::function<uint8_t()> getter, std::function<void(uint8_t)> setter,
                        const char* key) {
  SettingInfo s = SettingInfo::DynamicEnum(nameId, {}, std::move(getter), std::move(setter), key, StrId::STR_DOOR_MODE);
  s.enumStringValues.reserve(24);
  for (int hour = 0; hour < 24; hour++) {
    char label[6];
    snprintf(label, sizeof(label), "%02d:00", hour);
    s.enumStringValues.emplace_back(label);
  }
  return s;
}

}  // namespace

void forEachSetting(SettingVisitor visit, void* context) {
  const auto emit = [visit, context](auto&& info) { visit(context, info); };
  emit(SettingInfo::DynamicString(
      StrId::STR_DOOR_OFFICE_WIFI, [] { return DOOR_STORE.getOfficeSsid(); },
      [](const std::string& v) {
        DOOR_STORE.setOfficeSsid(v);
        DOOR_STORE.saveToFile();
      },
      "doorOfficeSsid", StrId::STR_DOOR_MODE));
  emit(SettingInfo::DynamicString(
      StrId::STR_DOOR_SERVER, [] { return DOOR_STORE.getServerAddress(); },
      [](const std::string& v) {
        DOOR_STORE.setServerAddress(v);
        DOOR_STORE.saveToFile();
      },
      "doorServer", StrId::STR_DOOR_MODE));
  emit(SettingInfo::DynamicString(
           StrId::STR_DOOR_TOKEN, [] { return DOOR_STORE.getToken(); },
           [](const std::string& v) {
             DOOR_STORE.setToken(v);
             DOOR_STORE.saveToFile();
           },
           "doorToken", StrId::STR_DOOR_MODE)
           .withObfuscated());
  emit(hourSetting(
      StrId::STR_DOOR_START_HOUR, [] { return DOOR_STORE.getStartHour(); },
      [](uint8_t v) {
        DOOR_STORE.setStartHour(v);
        DOOR_STORE.saveToFile();
      },
      "doorStartHour"));
  emit(hourSetting(
      StrId::STR_DOOR_END_HOUR, [] { return DOOR_STORE.getEndHour(); },
      [](uint8_t v) {
        DOOR_STORE.setEndHour(v);
        DOOR_STORE.saveToFile();
      },
      "doorEndHour"));
  emit(SettingInfo::DynamicEnum(
      StrId::STR_DOOR_ORIENTATION, {StrId::STR_PORTRAIT, StrId::STR_ORIENTATION_INVERTED},
      [] { return DOOR_STORE.getOrientation(); },
      [](uint8_t v) {
        DOOR_STORE.setOrientation(v);
        DOOR_STORE.saveToFile();
      },
      "doorOrientation", StrId::STR_DOOR_MODE));
}

}  // namespace doormode
