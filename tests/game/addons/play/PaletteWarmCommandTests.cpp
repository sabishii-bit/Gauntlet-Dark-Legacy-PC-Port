#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PaletteWarmCommand.h"
#include "game/addons/play/PaletteWarmStrategy.h"
#include "game/addons/play/PlayFinding.h"
#include "game/addons/play/StagePaletteBuilder.h"
#include "game/addons/play/StageScheduleBuilder.h"

using namespace gdl;
using game::AddonPlaySet;
using game::ListedStage;
using game::PaletteWarmCommand;
using game::PlayableAddon;
using game::PlayFinding;
using game::StageList;
using game::StageListEntry;
using game::StagePaletteBuilder;
using game::StagePaletteRow;
using game::StageSchedule;
using game::StageScheduleBuilder;
using game::WarmAnswer;
using game::WarmedPalette;

namespace {

using SharedAddon = std::shared_ptr<const PlayableAddon>;
using Texts = std::vector<std::string>;
using Rows = std::vector<StagePaletteRow>;
using Findings = std::vector<PlayFinding>;

constexpr std::string_view kStage = "base:G1";
constexpr std::string_view kWalkPalette =
    R"([{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}])";
constexpr std::string_view kPalette =
    R"([{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"},)"
    R"({"name":"relic","kind":"item","ref":"base:items#LOST_RELIC"},)"
    R"({"name":"pillar","kind":"object","ref":"base:objects#OLD_PILLAR","lender":"base:G2"},)"
    R"({"name":"neighbour","kind":"enemy","ref":"base:enemies#GRU","lender":"base:G1"}])";
constexpr u8 kWalker = 0;
constexpr u8 kRelic = 1;
constexpr u8 kPillar = 2;
constexpr u8 kNeighbour = 3;
constexpr std::string_view kTurnedPalette =
    R"([{"name":"relic","kind":"item","ref":"base:items#LOST_RELIC"},)"
    R"({"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}])";
constexpr u8 kTurnedRelic = 0;
constexpr u8 kTurnedWalker = 1;

class ScriptedWarmStrategy final : public game::PaletteWarmStrategy {
public:
    ScriptedWarmStrategy& lack(std::string_view name) {
        m_unknown.emplace_back(name);
        return *this;
    }

    ScriptedWarmStrategy& answer(std::string_view name, WarmAnswer answer) {
        m_answers.insert_or_assign(std::string(name), answer);
        return *this;
    }

    bool names(const PaletteEntry& entry, const PackageManifest& manifest) override {
        m_asked.push_back("names " + textOf(entry, manifest));
        return !std::ranges::contains(m_unknown, manifest.bytes.characters(entry.name));
    }

    WarmAnswer warm(const PaletteEntry& entry, const PackageManifest& manifest) override {
        m_asked.push_back("warm " + textOf(entry, manifest));
        const auto found = m_answers.find(manifest.bytes.characters(entry.name));
        return found == m_answers.end() ? WarmAnswer::Ready : found->second;
    }

    const Texts& asked() const noexcept { return m_asked; }

private:
    static std::string textOf(const PaletteEntry& entry, const PackageManifest& manifest) {
        const std::string thing = manifest.bytes.characters(entry.reference.object);
        return entry.lender.has_value()
                   ? thing + " of " + manifest.bytes.characters(entry.lender->source) + ":" +
                         manifest.bytes.characters(entry.lender->level)
                   : thing;
    }

    Texts m_unknown;
    std::map<std::string, WarmAnswer> m_answers;
    Texts m_asked;
};

PackageId idOf(u8 number) {
    PackageId id;
    id.bytes.at(0) = number;
    return id;
}

SharedAddon addonPlacing(u8 number, const std::vector<u8>& paletteEntries,
                         std::string_view palette = kPalette) {
    test::ManifestReading reading = test::BuiltManifestFacade::read(
        test::SampleTextFlyweight::changed(test::SampleTextFlyweight::kWalk, kWalkPalette, palette),
        test::GameTablesFactory::create());
    REQUIRE(reading.refusal == std::nullopt);
    AcceptedPackage package;
    package.manifest = std::move(reading.manifest);
    ListedStage stage{.source = "base", .level = "G1", .entries = {}};
    for (const u8 paletteEntry : paletteEntries) {
        StageListEntry entry;
        entry.paletteEntry = paletteEntry;
        stage.entries.push_back(entry);
    }
    PlayableAddon addon;
    addon.id = idOf(number);
    addon.package = std::make_shared<const AcceptedPackage>(std::move(package));
    addon.stageLists = {StageList{.providedEntry = 0, .stages = {std::move(stage)}}};
    return std::make_shared<const PlayableAddon>(std::move(addon));
}

AddonPlaySet setOf(std::vector<SharedAddon> addons) {
    return AddonPlaySet{.addons = std::move(addons), .preset = {}};
}

WarmedPalette warmed(const AddonPlaySet& set, ScriptedWarmStrategy& strategy) {
    return PaletteWarmCommand(set, kStage, strategy)
        .execute(StagePaletteBuilder::build(StageScheduleBuilder::build(set, kStage)));
}

PlayFinding finding(u8 number, AddonCode code, std::string_view name) {
    return PlayFinding{.addon = idOf(number),
                       .code = code,
                       .subject = std::string(name),
                       .level = std::string(kStage)};
}

} // namespace

TEST_CASE("a stage that needs nothing asks for nothing", "[addons][play]") {
    ScriptedWarmStrategy strategy;
    const WarmedPalette palette = warmed(setOf({}), strategy);
    CHECK(palette.dropped.empty());
    CHECK(palette.findings.empty());
    CHECK(strategy.asked().empty());
}

TEST_CASE("every name is asked for before the first thing is loaded, in the order of the rows",
          "[addons][play]") {
    ScriptedWarmStrategy strategy;
    const AddonPlaySet set =
        setOf({addonPlacing(1, {kPillar, kWalker}), addonPlacing(2, {kRelic, kWalker})});
    const WarmedPalette palette = warmed(set, strategy);
    CHECK(palette.dropped.empty());
    CHECK(palette.findings.empty());
    CHECK(strategy.asked() == Texts{"names GRU", "names OLD_PILLAR of base:G2", "names GRU",
                                    "names LOST_RELIC", "warm GRU", "warm OLD_PILLAR of base:G2",
                                    "warm GRU", "warm LOST_RELIC"});
}

TEST_CASE("an entry whose name does not exist is dropped and told by the palette's own name",
          "[addons][play]") {
    ScriptedWarmStrategy strategy;
    strategy.lack("relic");
    const WarmedPalette palette =
        warmed(setOf({addonPlacing(1, {kWalker, kRelic, kPillar})}), strategy);
    CHECK(palette.dropped == Rows{{.addon = 0, .paletteEntry = kRelic}});
    CHECK(palette.findings == Findings{finding(1, AddonCode::OpenName, "relic")});
    CHECK(strategy.asked() == Texts{"names GRU", "names LOST_RELIC", "names OLD_PILLAR of base:G2",
                                    "warm GRU", "warm OLD_PILLAR of base:G2"});
}

TEST_CASE("an entry whose art does not load is dropped and told, and the others stay",
          "[addons][play]") {
    ScriptedWarmStrategy strategy;
    strategy.answer("walker", WarmAnswer::LoadFailed);
    const WarmedPalette palette = warmed(setOf({addonPlacing(1, {kWalker, kRelic})}), strategy);
    CHECK(palette.dropped == Rows{{.addon = 0, .paletteEntry = kWalker}});
    CHECK(palette.findings == Findings{finding(1, AddonCode::OpenLoad, "walker")});
    CHECK(strategy.asked().back() == "warm LOST_RELIC");
}

TEST_CASE("a name that turns out to be missing while its art is looked for is told as a name",
          "[addons][play]") {
    ScriptedWarmStrategy strategy;
    strategy.answer("pillar", WarmAnswer::NoName);
    const WarmedPalette palette = warmed(setOf({addonPlacing(1, {kPillar, kRelic})}), strategy);
    CHECK(palette.dropped == Rows{{.addon = 0, .paletteEntry = kPillar}});
    CHECK(palette.findings == Findings{finding(1, AddonCode::OpenName, "pillar")});
}

TEST_CASE("a palette entry is told once, however many arrivals use it, and all of them are left "
          "out",
          "[addons][play]") {
    std::vector<u8> placed(100, kRelic);
    placed.at(40) = kWalker;
    const AddonPlaySet set = setOf({addonPlacing(1, placed)});
    ScriptedWarmStrategy strategy;
    strategy.lack("relic");
    const WarmedPalette palette = warmed(set, strategy);
    CHECK(palette.findings == Findings{finding(1, AddonCode::OpenName, "relic")});
    StageSchedule schedule = StageScheduleBuilder::build(set, kStage);
    schedule.leaveOut(palette.dropped);
    REQUIRE(schedule.arrivals.size() == 1);
    CHECK(schedule.arrivals.front().source == 40);
}

TEST_CASE("an add-on that rests as the ninth is not asked for and not told that it lacks a name",
          "[addons][play]") {
    ScriptedWarmStrategy strategy;
    strategy.lack("relic");
    std::vector<SharedAddon> addons;
    for (u8 number = 1; number <= 8; ++number) {
        addons.push_back(addonPlacing(number, {kWalker}));
    }
    addons.push_back(addonPlacing(9, {kRelic}));
    const WarmedPalette palette = warmed(setOf(std::move(addons)), strategy);
    CHECK(palette.dropped.empty());
    CHECK(palette.findings.empty());
    CHECK_FALSE(std::ranges::contains(strategy.asked(), "names LOST_RELIC"));
}

TEST_CASE("each add-on is told what it lacks itself, the missing names first", "[addons][play]") {
    ScriptedWarmStrategy strategy;
    strategy.lack("relic").answer("walker", WarmAnswer::LoadFailed);
    const AddonPlaySet set = setOf({addonPlacing(1, {kWalker, kPillar}), addonPlacing(2, {kPillar}),
                                    addonPlacing(3, {kWalker, kRelic}), addonPlacing(4, {kRelic})});
    const WarmedPalette palette = warmed(set, strategy);
    CHECK(palette.dropped == Rows{{.addon = 2, .paletteEntry = kRelic},
                                  {.addon = 3, .paletteEntry = kRelic},
                                  {.addon = 0, .paletteEntry = kWalker},
                                  {.addon = 2, .paletteEntry = kWalker}});
    CHECK(palette.findings == Findings{finding(3, AddonCode::OpenName, "relic"),
                                       finding(4, AddonCode::OpenName, "relic"),
                                       finding(1, AddonCode::OpenLoad, "walker"),
                                       finding(3, AddonCode::OpenLoad, "walker")});
}

TEST_CASE("each add-on's things are looked up in its own palette", "[addons][play]") {
    ScriptedWarmStrategy strategy;
    strategy.lack("relic");
    const AddonPlaySet set =
        setOf({addonPlacing(1, {kWalker, kRelic}),
               addonPlacing(2, {kTurnedRelic, kTurnedWalker}, kTurnedPalette)});
    const WarmedPalette palette = warmed(set, strategy);
    CHECK(strategy.asked() == Texts{"names GRU", "names LOST_RELIC", "names LOST_RELIC",
                                    "names GRU", "warm GRU", "warm GRU"});
    CHECK(palette.dropped ==
          Rows{{.addon = 0, .paletteEntry = kRelic}, {.addon = 1, .paletteEntry = kTurnedRelic}});
    CHECK(palette.findings == Findings{finding(1, AddonCode::OpenName, "relic"),
                                       finding(2, AddonCode::OpenName, "relic")});
}

TEST_CASE("a base level that lends to itself is warmed like any other lender", "[addons][play]") {
    ScriptedWarmStrategy strategy;
    const WarmedPalette palette = warmed(setOf({addonPlacing(1, {kPillar, kNeighbour})}), strategy);
    CHECK(palette.dropped.empty());
    CHECK(palette.findings.empty());
    CHECK(strategy.asked() == Texts{"names OLD_PILLAR of base:G2", "names GRU of base:G1",
                                    "warm OLD_PILLAR of base:G2", "warm GRU of base:G1"});
}

TEST_CASE("a stage that is opened again asks again", "[addons][play]") {
    ScriptedWarmStrategy strategy;
    strategy.answer("walker", WarmAnswer::LoadFailed);
    const AddonPlaySet set = setOf({addonPlacing(1, {kWalker})});
    CHECK(warmed(set, strategy).findings.size() == 1);
    CHECK(warmed(set, strategy).findings.size() == 1);
    strategy.answer("walker", WarmAnswer::Ready);
    CHECK(warmed(set, strategy).findings.empty());
    CHECK(strategy.asked().size() == 6);
}
