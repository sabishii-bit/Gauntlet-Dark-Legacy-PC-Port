#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

namespace gdl::game {

enum class AddonVerb : u8 {
    Check,
    Pack,
    Run,
    Install,
    Remove,
    Enable,
    Disable,
    Export,
    List,
    Set,
    Order
};

enum class AddonStoreUse : u8 { None, Mount, Read, Write };

enum class AddonWordKind : u8 {
    Path,
    PackageId,
    PackageOrAddonId,
    OrderPlace,
    SettingName,
    SettingValue,
    SettingAssignment,
    CheckDepth,
    GameValue
};

struct AddonVerbRow {
    AddonVerb verb;
    std::string_view name;
    std::span<const AddonWordKind> arguments;
    AddonStoreUse store;
    std::string_view successResult;
    std::optional<AddonCode> successCode;
};

enum class AddonOption : u8 { Report, Depth, Setting, Game };

struct AddonOptionRow {
    AddonOption option;
    std::string_view name;
    std::optional<AddonWordKind> value;
    std::optional<AddonVerb> onlyVerb;
};

class AddonVerbFlyweight {
public:
    static std::span<const AddonVerbRow> verbs();
    static std::span<const AddonOptionRow> options();
    static const AddonVerbRow& verb(AddonVerb verb);
    static const AddonVerbRow* verbNamed(std::string_view word);
    static const AddonOptionRow* optionNamed(std::string_view word);
};

} // namespace gdl::game
