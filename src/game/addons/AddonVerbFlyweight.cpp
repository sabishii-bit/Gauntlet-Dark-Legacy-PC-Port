#include "game/addons/AddonVerbFlyweight.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl::game {

namespace {

constexpr std::array kOnePath{AddonWordKind::Path};
constexpr std::array kTwoPaths{AddonWordKind::Path, AddonWordKind::Path};
constexpr std::array kOnePackage{AddonWordKind::PackageId};
constexpr std::array kPackageAndPath{AddonWordKind::PackageId, AddonWordKind::Path};
constexpr std::array kAddonAndSetting{AddonWordKind::PackageOrAddonId, AddonWordKind::SettingName,
                                      AddonWordKind::SettingValue};
constexpr std::array kAddonAndPlace{AddonWordKind::PackageOrAddonId, AddonWordKind::OrderPlace};

constexpr std::string_view kAccepted = "accepted";
constexpr std::string_view kDone = "done";

constexpr std::array kVerbs{
    AddonVerbRow{AddonVerb::Check, "--addon-check", kOnePath, AddonStoreUse::None, kAccepted},
    AddonVerbRow{AddonVerb::Pack, "--addon-pack", kTwoPaths, AddonStoreUse::None, kAccepted},
    AddonVerbRow{AddonVerb::Run, "--addon-run", kOnePath, AddonStoreUse::Mount, kAccepted},
    AddonVerbRow{AddonVerb::Install, "--addon-install", kOnePath, AddonStoreUse::Write, kDone},
    AddonVerbRow{AddonVerb::Remove, "--addon-remove", kOnePackage, AddonStoreUse::Write, kDone},
    AddonVerbRow{AddonVerb::Enable, "--addon-enable", kOnePackage, AddonStoreUse::Write, kDone},
    AddonVerbRow{AddonVerb::Disable, "--addon-disable", kOnePackage, AddonStoreUse::Write, kDone},
    AddonVerbRow{AddonVerb::Export, "--addon-export", kPackageAndPath, AddonStoreUse::Read, kDone},
    AddonVerbRow{AddonVerb::List, "--addon-list", {}, AddonStoreUse::Read, kDone},
    AddonVerbRow{AddonVerb::Set, "--addon-set", kAddonAndSetting, AddonStoreUse::Write, kDone},
    AddonVerbRow{AddonVerb::Order, "--addon-order", kAddonAndPlace, AddonStoreUse::Write, kDone},
};

constexpr AddonOptionRow gameOption(std::string_view name,
                                    std::optional<AddonWordKind> value = std::nullopt) {
    return {AddonOption::Game, name, value, AddonVerb::Run};
}

constexpr std::array kOptions{
    AddonOptionRow{AddonOption::Report, "--report", AddonWordKind::Path, std::nullopt},
    AddonOptionRow{AddonOption::Depth, "--depth", AddonWordKind::CheckDepth, AddonVerb::Check},
    AddonOptionRow{AddonOption::Setting, "--setting", AddonWordKind::SettingAssignment,
                   AddonVerb::Run},
    gameOption("--scenario", AddonWordKind::Path),
    gameOption("--assets", AddonWordKind::Path),
    gameOption("--data", AddonWordKind::Path),
    gameOption("--movie", AddonWordKind::GameValue),
    gameOption("--frames", AddonWordKind::GameValue),
    gameOption("--title"),
    gameOption("--demo"),
    gameOption("--screensaver"),
    gameOption("--no-vsync"),
    gameOption("--validation"),
    gameOption("--no-validation"),
};

template <class Row> const Row* rowNamed(std::span<const Row> rows, std::string_view word) {
    const auto found = std::ranges::find(rows, word, &Row::name);
    return found == rows.end() ? nullptr : &*found;
}

} // namespace

std::span<const AddonVerbRow> AddonVerbFlyweight::verbs() {
    return kVerbs;
}

std::span<const AddonOptionRow> AddonVerbFlyweight::options() {
    return kOptions;
}

const AddonVerbRow& AddonVerbFlyweight::verb(AddonVerb verb) {
    return kVerbs.at(static_cast<usize>(verb));
}

const AddonVerbRow* AddonVerbFlyweight::verbNamed(std::string_view word) {
    return rowNamed(verbs(), word);
}

const AddonOptionRow* AddonVerbFlyweight::optionNamed(std::string_view word) {
    return rowNamed(options(), word);
}

} // namespace gdl::game
