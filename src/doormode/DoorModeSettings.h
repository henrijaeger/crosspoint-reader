#pragma once
#include "SettingsList.h"

namespace doormode {
// Visits the web-only Door Sign settings (DoorModeStore) for forEachBaseSetting().
void forEachSetting(SettingVisitor visit, void* context);
}  // namespace doormode
