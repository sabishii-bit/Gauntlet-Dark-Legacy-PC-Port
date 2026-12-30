#pragma once

#include <string>
#include <string_view>
#include <variant>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

using SettingNumber = Expected<s32, AddonWord>;
using StoredSettingValue = std::variant<bool, s32, std::string>;

class SettingValueRuleChain {
public:
    static SettingNumber numberOfWord(const PackageManifest& manifest,
                                      const PackageSetting& setting, std::string_view word);
    static SettingNumber numberOfStored(const PackageManifest& manifest,
                                        const PackageSetting& setting,
                                        const StoredSettingValue& stored);
};

} // namespace gdl
