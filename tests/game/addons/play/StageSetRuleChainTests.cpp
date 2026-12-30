#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PlaySetVerdict.h"
#include "game/addons/play/StageSetRuleChain.h"

using namespace gdl;
using game::ListedStage;
using game::PlayableAddon;
using game::SetFinding;
using game::StageList;
using game::StageListEntry;
using game::StageSetRuleChain;

namespace {

using SharedAddon = std::shared_ptr<const PlayableAddon>;
using AddonList = std::vector<SharedAddon>;
using Findings = std::vector<SetFinding>;

constexpr bool kByItself = true;
constexpr bool kWithOthers = false;

PackageId idStartingWith(u8 first) {
    PackageId id;
    id.bytes.at(0) = first;
    return id;
}

StageListEntry entryOf(u8 count, u16 limit) {
    StageListEntry entry;
    entry.count = count;
    entry.limit = limit;
    return entry;
}

ListedStage stageOf(std::string_view level, std::vector<StageListEntry> entries) {
    return ListedStage{
        .source = "base", .level = std::string(level), .entries = std::move(entries)};
}

SharedAddon addonWith(u8 id, std::vector<StageList> lists) {
    PlayableAddon addon;
    addon.id = idStartingWith(id);
    addon.stageLists = std::move(lists);
    return std::make_shared<const PlayableAddon>(std::move(addon));
}

SharedAddon addonAsking(u8 id, std::vector<ListedStage> stages) {
    return addonWith(id, {StageList{.providedEntry = 0, .stages = std::move(stages)}});
}

SharedAddon addonAsking(u8 id, u16 placements) {
    return addonAsking(id, {stageOf("G1", {entryOf(1, placements)})});
}

SetFinding sum(u8 id, u64 found, bool isByItself, std::string_view stage = "base:G1") {
    return {.id = idStartingWith(id),
            .code = AddonCode::DefinitionSum,
            .values = {RefusalValue::ofText(stage), RefusalValue::ofInteger(found),
                       RefusalValue::ofInteger(256)},
            .leavesTheSet = false,
            .exceedsByItself = isByItself};
}

Findings findingsOver(const AddonList& addons) {
    return StageSetRuleChain::sumFindings(addons);
}

} // namespace

TEST_CASE("256 placements for a stage are silent and one more is told", "[game][addons][play]") {
    CHECK(findingsOver({}).empty());
    CHECK(findingsOver({addonAsking(1, 256)}).empty());
    CHECK(findingsOver({addonAsking(1, 257)}) == Findings{sum(1, 257, kByItself)});

    CHECK(findingsOver({addonAsking(1, 200), addonAsking(2, 56)}).empty());
    CHECK(findingsOver({addonAsking(1, 200), addonAsking(2, 57)}) ==
          Findings{sum(2, 257, kWithOthers)});
}

TEST_CASE("an entry asks for its count in each of its turns", "[game][addons][play]") {
    CHECK(
        findingsOver({addonAsking(1, {stageOf("G1", {entryOf(20, 12), entryOf(2, 8)})})}).empty());
    CHECK(findingsOver({addonAsking(1, {stageOf("G1", {entryOf(20, 12), entryOf(1, 17)})})}) ==
          Findings{sum(1, 257, kByItself)});
    CHECK(findingsOver({addonAsking(1, {stageOf("G1", {entryOf(20, 256)})})}) ==
          Findings{sum(1, 5'120, kByItself)});
}

TEST_CASE("an entry without a limit counts once", "[game][addons][play]") {
    StageListEntry entry;
    entry.count = 16;
    std::vector<StageListEntry> entries(16, entry);
    CHECK(findingsOver({addonAsking(1, {stageOf("G1", entries)})}).empty());

    entries.emplace_back();
    CHECK(findingsOver({addonAsking(1, {stageOf("G1", entries)})}) ==
          Findings{sum(1, 257, kByItself)});
}

TEST_CASE("the placements of two stages do not add up", "[game][addons][play]") {
    const SharedAddon both =
        addonAsking(1, {stageOf("G1", {entryOf(1, 256)}), stageOf("G2", {entryOf(1, 256)})});
    CHECK(findingsOver({both}).empty());
    CHECK(findingsOver({both, addonAsking(2, {stageOf("G3", {entryOf(1, 256)})})}).empty());
    CHECK(findingsOver({both, addonAsking(2, {stageOf("G2", {entryOf(1, 1)})})}) ==
          Findings{sum(2, 257, kWithOthers, "base:G2")});
}

TEST_CASE("a level of the same name in another source is another stage", "[game][addons][play]") {
    ListedStage elsewhere = stageOf("G1", {entryOf(1, 200)});
    elsewhere.source = "other";
    CHECK(findingsOver({addonAsking(1, {stageOf("G1", {entryOf(1, 200)}), elsewhere})}).empty());
}

TEST_CASE("all lists of an add-on count for a stage", "[game][addons][play]") {
    const StageList first{.providedEntry = 0, .stages = {stageOf("G1", {entryOf(1, 200)})}};
    const StageList second{.providedEntry = 2, .stages = {stageOf("G1", {entryOf(1, 100)})}};
    CHECK(findingsOver({addonWith(1, {first, second})}) == Findings{sum(1, 300, kByItself)});
}

TEST_CASE("an add-on that asks for too much by itself is told so whatever came before it",
          "[game][addons][play]") {
    CHECK(findingsOver({addonAsking(1, 200), addonAsking(2, 100), addonAsking(3, 300)}) ==
          Findings{sum(2, 300, kWithOthers), sum(3, 300, kByItself)});
    CHECK(findingsOver({addonAsking(3, 300), addonAsking(1, 200), addonAsking(2, 100)}) ==
          Findings{sum(3, 300, kByItself)});
}

TEST_CASE("an add-on that is over by itself and brings the sum over is told once",
          "[game][addons][play]") {
    CHECK(findingsOver({addonAsking(1, 100), addonAsking(2, 300)}) ==
          Findings{sum(2, 300, kByItself)});
}

TEST_CASE("only the add-on that brings the sum over is told of a sum with others",
          "[game][addons][play]") {
    CHECK(findingsOver({addonAsking(1, 200), addonAsking(2, 57), addonAsking(3, 1),
                        addonAsking(4, 200)}) == Findings{sum(2, 257, kWithOthers)});
}

TEST_CASE("an add-on is told once for each stage in the order of the stages' names",
          "[game][addons][play]") {
    const SharedAddon full =
        addonAsking(1, {stageOf("G2", {entryOf(1, 257)}), stageOf("G1", {entryOf(1, 200)})});
    const SharedAddon later =
        addonAsking(2, {stageOf("G2", {entryOf(1, 300)}), stageOf("G1", {entryOf(1, 100)})});
    CHECK(findingsOver({full, later}) == Findings{sum(1, 257, kByItself, "base:G2"),
                                                  sum(2, 300, kWithOthers, "base:G1"),
                                                  sum(2, 300, kByItself, "base:G2")});
}
