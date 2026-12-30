#include "game/addons/AddonVerbFlyweight.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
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
constexpr AddonCode kAcceptedCode = AddonCode::CheckAccepted;
constexpr AddonCode kDoneCode = AddonCode::StoreDone;

constexpr std::array kVerbs{
    AddonVerbRow{AddonVerb::Check, "--addon-check", kOnePath, AddonStoreUse::Read, kAccepted,
                 kAcceptedCode},
    AddonVerbRow{AddonVerb::Pack, "--addon-pack", kTwoPaths, AddonStoreUse::None, kAccepted,
                 kAcceptedCode},
    AddonVerbRow{AddonVerb::Run, "--addon-run", kOnePath, AddonStoreUse::Mount, kAccepted,
                 kAcceptedCode},
    AddonVerbRow{AddonVerb::Install, "--addon-install", kOnePath, AddonStoreUse::Write, kDone,
                 kDoneCode},
    AddonVerbRow{AddonVerb::Remove, "--addon-remove", kOnePackage, AddonStoreUse::Write, kDone,
                 kDoneCode},
    AddonVerbRow{AddonVerb::Enable, "--addon-enable", kOnePackage, AddonStoreUse::Write, kDone,
                 kDoneCode},
    AddonVerbRow{AddonVerb::Disable, "--addon-disable", kOnePackage, AddonStoreUse::Write, kDone,
                 kDoneCode},
    AddonVerbRow{AddonVerb::Export, "--addon-export", kPackageAndPath, AddonStoreUse::Read, kDone,
                 kDoneCode},
    AddonVerbRow{AddonVerb::List, "--addon-list", {}, AddonStoreUse::Read, kDone, kDoneCode},
    AddonVerbRow{AddonVerb::Set, "--addon-set", kAddonAndSetting, AddonStoreUse::Write, kDone,
                 kDoneCode},
    AddonVerbRow{AddonVerb::Order, "--addon-order", kAddonAndPlace, AddonStoreUse::Write, kDone,
                 kDoneCode},
};

constexpr bool takesAReport(const AddonVerbRow& /*row*/) {
    return true;
}

constexpr bool takesAStore(const AddonVerbRow& row) {
    return row.store == AddonStoreUse::Read || row.store == AddonStoreUse::Write;
}

template <auto Takes> consteval auto verbsThat() {
    std::array<AddonVerb, std::ranges::count_if(kVerbs, Takes)> verbs{};
    usize taken = 0;
    for (const AddonVerbRow& row : kVerbs) {
        if (Takes(row)) {
            verbs.at(taken++) = row.verb;
        }
    }
    return verbs;
}

constexpr auto kVerbsWithAReport = verbsThat<takesAReport>();
constexpr auto kVerbsWithAStore = verbsThat<takesAStore>();
constexpr std::array kCheckAlone{AddonVerb::Check};
constexpr std::array kRunAlone{AddonVerb::Run};

constexpr AddonOptionRow gameOption(std::string_view name,
                                    std::optional<AddonWordKind> value = std::nullopt) {
    return {AddonOption::Game, name, value, kRunAlone};
}

constexpr std::array kOptions{
    AddonOptionRow{AddonOption::Report, "--report", AddonWordKind::Path, kVerbsWithAReport},
    AddonOptionRow{AddonOption::Depth, "--depth", AddonWordKind::CheckDepth, kCheckAlone},
    AddonOptionRow{AddonOption::Setting, "--setting", AddonWordKind::SettingAssignment, kRunAlone},
    AddonOptionRow{AddonOption::Store, "--addon-store", AddonWordKind::Path, kVerbsWithAStore},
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

consteval bool hasOneRowForEachOptionOfTheVerbs() {
    for (usize option = 0; option < static_cast<usize>(AddonOption::Game); ++option) {
        if (std::ranges::count(kOptions, static_cast<AddonOption>(option),
                               &AddonOptionRow::option) != 1) {
            return false;
        }
    }
    return true;
}

static_assert(hasOneRowForEachOptionOfTheVerbs());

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
