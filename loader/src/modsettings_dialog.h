#pragma once
#include <cubays/cubays.h>
#include "../ui/uiapi.h"
#include <string>
#include <vector>

namespace cucu::modsettings {

struct ParsedSetting {
    std::string key, labelEn, labelZh, hintEn, hintZh, unitsEn, unitsZh, def;
    int type = CU_SETTING_BOOL, min = 0, max = 0;
    std::vector<std::string> optValue, optEn, optZh;
    std::vector<CuModSettingOption> opts; // SDK view, populated only after parsing
};

// The modal dialog runs a nested message loop. Keep owned strings across hot reloads.
struct Field {
    ParsedSetting spec;
    std::string initial, value;
};
std::vector<Field> readFields(const std::string& id);
bool saveField(const std::string& id, const Field& field);
void openDialog(const std::string& id);

} // namespace cucu::modsettings
