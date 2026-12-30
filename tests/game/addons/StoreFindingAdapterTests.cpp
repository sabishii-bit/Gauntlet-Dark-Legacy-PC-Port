#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

#include "game/addons/FindingLineBuilder.h"
#include "game/addons/StoreFindingAdapter.h"

namespace {

using namespace gdl;
using game::StoreFindingAdapter;
using test::opened::OpenedStoreFixture;
using Verdict = FindingVerdict;

constexpr VersionNumbers kGame{1, 2, 0};
constexpr VersionNumbers kLaterGame{1, 3, 0};
constexpr SystemRefusal kRefusedByTheSystem{.number = 5};
constexpr u64 kLongText = 9'000'000;
constexpr u64 kPlaceInAPart = 66;

struct AnsweredCode {
    AddonCode code;
    std::string_view line;
    Verdict verdict;
};

constexpr std::array kAnsweredCodes{
    AnsweredCode{AddonCode::StoreRootRefused, "error store.root-refused", Verdict::Refused},
    AnsweredCode{AddonCode::StoreNotAStore, "error store.not-a-store", Verdict::Refused},
    AnsweredCode{AddonCode::StorePathTooLong, "error store.path-too-long", Verdict::Failed},
    AnsweredCode{AddonCode::StoreBusy, "error store.busy", Verdict::Failed},
    AnsweredCode{AddonCode::StoreNoLock, "error store.no-lock os=5", Verdict::Failed},
    AnsweredCode{AddonCode::StoreLockMoved, "error store.lock-moved", Verdict::Failed},
    AnsweredCode{AddonCode::StoreLink, "error store.link", Verdict::Failed},
    AnsweredCode{AddonCode::StoreNewer, "error store.newer", Verdict::Failed},
    AnsweredCode{AddonCode::StoreIndexUnreadable, "error store.index-unreadable os=5",
                 Verdict::Failed},
    AnsweredCode{AddonCode::StoreIndexNotLocal, "error store.index-not-local", Verdict::Failed},
    AnsweredCode{AddonCode::StoreDamaged, "error store.damaged", Verdict::Failed},
    AnsweredCode{AddonCode::StoreIncomplete, "error store.incomplete", Verdict::Failed},
    AnsweredCode{AddonCode::StoreUnpublishable, "error store.unpublishable", Verdict::Failed},
    AnsweredCode{AddonCode::StoreUnwritable, "error store.unwritable os=5", Verdict::Failed}};

StoreFindingAdapter adapter() {
    return StoreFindingAdapter(kGame);
}

std::string lineOf(const Finding& finding) {
    std::string line = game::FindingLineBuilder::build(finding);
    REQUIRE(line.ends_with('\n'));
    line.pop_back();
    return line;
}

std::vector<std::string> linesOf(const std::vector<Finding>& findings) {
    std::vector<std::string> lines;
    lines.reserve(findings.size());
    for (const Finding& finding : findings) {
        lines.push_back(lineOf(finding));
    }
    return lines;
}

std::string aboutTheStore(std::string_view line) {
    return "-:0:0 " + std::string(line);
}

FindingListBuilder judged(const Finding& finding) {
    FindingListBuilder findings(EscapedText::ofNoFile());
    findings.add(finding);
    return findings;
}

void checkVerdict(const Finding& finding, Verdict verdict) {
    const FindingListBuilder findings = judged(finding);
    CHECK(findings.verdict() == verdict);
    CHECK(findings.failureReason() ==
          (verdict == Verdict::Failed ? std::optional(AddonWord::Store) : std::nullopt));
}

StoreView viewWith(AddonCode code) {
    StoreView view;
    view.code = code;
    view.refusal = kRefusedByTheSystem;
    return view;
}

EscapedText named(std::string_view name) {
    return FileNameTextAdapter::fromBytes(name);
}

PackageId idOf(u8 first) {
    PackageId id;
    id.bytes.front() = first;
    return id;
}

} // namespace

TEST_CASE("each answer of an opening is a line about the store with its reason",
          "[game][addons][store]") {
    for (const AnsweredCode& answered : kAnsweredCodes) {
        CAPTURE(answered.line);
        const auto findings = adapter().ofOpening({.mode = StoreMode::Unavailable,
                                                   .code = answered.code,
                                                   .refusal = kRefusedByTheSystem});
        REQUIRE(linesOf(findings) == std::vector{aboutTheStore(answered.line)});
        checkVerdict(findings.front(), answered.verdict);
    }
    CHECK(linesOf(adapter().ofOpening(
              {.mode = StoreMode::Unavailable, .code = AddonCode::StoreUnwritable})) ==
          std::vector<std::string>{"-:0:0 error store.unwritable"});
    CHECK(adapter().ofOpening({}).empty());
}

TEST_CASE("the note of an opening stands before its refusal", "[game][addons][store]") {
    const Finding note = test::recovered::noteOf(AddonCode::StoreRebuilt, {1, 2, 3});
    CHECK(linesOf(adapter().ofOpening({.mode = StoreMode::Writer, .note = note})) ==
          std::vector<std::string>{"-:0:0 note store.rebuilt restored=1 adopted=2 refused=3"});
    CHECK(linesOf(adapter().ofOpening({.mode = StoreMode::Unavailable,
                                       .code = AddonCode::StoreUnwritable,
                                       .refusal = kRefusedByTheSystem,
                                       .note = note})) ==
          std::vector<std::string>{"-:0:0 note store.rebuilt restored=1 adopted=2 refused=3",
                                   "-:0:0 error store.unwritable os=5"});
}

TEST_CASE("an opening tells the game that the store needs and the game that asked",
          "[game][addons][store]") {
    CHECK(linesOf(adapter().ofOpening({.mode = StoreMode::Unavailable,
                                       .code = AddonCode::StoreNewer,
                                       .neededGame = kLaterGame})) ==
          std::vector<std::string>{"-:0:0 error store.newer needs=1.3.0 have=1.2.0"});
}

TEST_CASE("a list that is too long is told with its length, the limit and what is being removed",
          "[game][addons][store]") {
    OpenedStoreFixture fixture;
    fixture.builder()
        .installed(test::recovered::lamp())
        .installed(test::recovered::maze())
        .installed(test::recovered::cave());
    StoreOpening opening = fixture.open();
    REQUIRE(opening.store != nullptr);
    StoreIndexMemento wanted = opening.store->index();
    REQUIRE(wanted.entries.size() == 3);
    wanted.entries.at(0).removing = true;
    wanted.entries.at(2).removing = true;
    REQUIRE_FALSE(opening.store->publish(wanted).has_value());

    opening.code = AddonCode::StoreFull;
    opening.indexBytes = kLongText;
    const std::vector<std::string> told{
        "-:0:0 error store.full found=9000000 limit=2097152 removing=2"};
    CHECK(linesOf(adapter().ofOpening(opening)) == told);
    const Finding published = StoreFindingAdapter::ofPublish(
        {.code = AddonCode::StoreFull, .textBytes = kLongText}, opening.store->index());
    CHECK(lineOf(published) == told.front());
    checkVerdict(published, Verdict::Refused);

    opening.store.reset();
    CHECK(
        linesOf(adapter().ofOpening(opening)) ==
        std::vector<std::string>{"-:0:0 error store.full found=9000000 limit=2097152 removing=0"});
}

TEST_CASE("a refused root and a refused publishing name the store and the system's number",
          "[game][addons][store]") {
    CHECK(lineOf(StoreFindingAdapter::ofRoot({.code = AddonCode::StoreRootRefused})) ==
          "-:0:0 error store.root-refused");
    CHECK(lineOf(StoreFindingAdapter::ofRoot(
              {.code = AddonCode::StoreNoLock, .refusal = kRefusedByTheSystem})) ==
          "-:0:0 error store.no-lock os=5");
    CHECK(lineOf(StoreFindingAdapter::ofPublish({.refusal = kRefusedByTheSystem}, {})) ==
          "-:0:0 error store.unwritable os=5");
    CHECK(lineOf(StoreFindingAdapter::ofPublish(
              {.code = AddonCode::StoreLockMoved, .refusal = kRefusedByTheSystem}, {})) ==
          "-:0:0 error store.lock-moved");
}

TEST_CASE("the condition of a store that is only looked at is a warning", "[game][addons][store]") {
    CHECK_FALSE(adapter().ofCondition({}).has_value());
    for (const auto& [code, line] : std::array<std::pair<AddonCode, std::string_view>, 4>{
             {{AddonCode::StoreDamaged, "warning store.damaged"},
              {AddonCode::StoreLink, "warning store.link"},
              {AddonCode::StoreIndexUnreadable, "warning store.index-unreadable os=5"},
              {AddonCode::StoreIndexNotLocal, "warning store.index-not-local"}}}) {
        CAPTURE(line);
        const auto condition = adapter().ofCondition(viewWith(code));
        REQUIRE(condition.has_value());
        CHECK(lineOf(*condition) == aboutTheStore(line));
        checkVerdict(*condition, Verdict::Accepted);
    }
    StoreView laterStore = viewWith(AddonCode::StoreNewer);
    laterStore.neededGame = kLaterGame;
    const auto newer = adapter().ofCondition(laterStore);
    REQUIRE(newer.has_value());
    CHECK(lineOf(*newer) == "-:0:0 warning store.newer needs=1.3.0 have=1.2.0");
}

TEST_CASE("a word that names no single add-on is told escaped", "[game][addons][store]") {
    const Finding unknown =
        StoreFindingAdapter::ofWord("no such%", {.code = AddonCode::StoreUnknownPackage});
    CHECK(lineOf(unknown) == "-:0:0 error store.unknown-package id=no%20such%25");
    checkVerdict(unknown, Verdict::Refused);
    CHECK(lineOf(StoreFindingAdapter::ofWord("evening-walk",
                                             {.code = AddonCode::StoreAmbiguousId, .found = 2})) ==
          "-:0:0 error store.ambiguous-id id=evening-walk found=2");
}

TEST_CASE("a refused source is told at its own place unless the store refused it as a whole",
          "[game][addons][store]") {
    const EscapedText source = named("a walk.gwad");
    CHECK(lineOf(StoreFindingAdapter::ofSource({.code = AddonCode::StoreSourceInside}, source)) ==
          "a%20walk.gwad:0:0 error store.source-inside");
    CHECK(lineOf(StoreFindingAdapter::ofSource({.code = AddonCode::StoreNowTrusted}, source)) ==
          "a%20walk.gwad:0:0 note store.now-trusted");
    CHECK(lineOf(StoreFindingAdapter::ofSource(
              {.code = AddonCode::ApiDraft,
               .part = "addon.json",
               .place = kPlaceInAPart,
               .values = {RefusalValue::ofInteger(1), RefusalValue::ofInteger(1),
                          RefusalValue::ofInteger(2)}},
              source)) ==
          "a%20walk.gwad!addon.json:1:67 error api.draft declared=1 found=1 needs=2");
    const Finding noSpace = StoreFindingAdapter::ofSource(
        {.code = AddonCode::StoreNoSpace,
         .values = {RefusalValue::ofInteger(609), RefusalValue::ofInteger(7)}},
        source);
    CHECK(lineOf(noSpace) == "-:0:0 error store.no-space needed=609 free=7");
    checkVerdict(noSpace, Verdict::Failed);
    CHECK(lineOf(StoreFindingAdapter::ofSource({.code = AddonCode::StoreNameTaken}, source)) ==
          "-:0:0 error store.name-taken");
    CHECK(lineOf(StoreFindingAdapter::ofSource({.code = AddonCode::StorePathTooLong}, source)) ==
          "-:0:0 error store.path-too-long");
}

TEST_CASE("a stored package is refused without the place in it", "[game][addons][store]") {
    const Finding draft = StoreFindingAdapter::ofStoredPackage(
        {.code = AddonCode::ApiDraft,
         .part = "addon.json",
         .place = kPlaceInAPart,
         .values = {RefusalValue::ofInteger(1), RefusalValue::ofInteger(1),
                    RefusalValue::ofInteger(2)}});
    CHECK(lineOf(draft) == "-:0:0 error api.draft declared=1 found=1 needs=2");
    checkVerdict(draft, Verdict::Refused);
    checkVerdict(StoreFindingAdapter::ofStoredPackage({.code = AddonCode::PackageUnreadable}),
                 Verdict::Failed);
}

TEST_CASE("a refused export names the target only when the target is at fault",
          "[game][addons][store]") {
    const EscapedText target = named("copy.gwad");
    const Finding exists = adapter().ofExport(
        {.reason = {.code = AddonCode::StoreTargetExists}, .isAboutTheTarget = true}, target);
    CHECK(lineOf(exists) == "copy.gwad:0:0 error store.target-exists");
    checkVerdict(exists, Verdict::Refused);
    CHECK(lineOf(adapter().ofExport({.reason = {.code = AddonCode::PackageCorrupt}}, target)) ==
          "-:0:0 error package.corrupt");
    CHECK(lineOf(adapter().ofExport(
              {.reason = {.code = AddonCode::StoreNewer}, .neededGame = kLaterGame}, target)) ==
          "-:0:0 error store.newer needs=1.3.0 have=1.2.0");
    const Finding unwritten = adapter().ofExport(
        {.reason = {.code = AddonCode::PackOutput, .values = {RefusalValue::ofInteger(5)}},
         .isAboutTheTarget = true},
        target);
    CHECK(lineOf(unwritten) == "copy.gwad:0:0 error pack.output os=5");
    CHECK(judged(unwritten).failureReason() == AddonWord::Io);
}

TEST_CASE("two add-ons that clash are told by the thing and by both packages",
          "[game][addons][store]") {
    const std::string zeros(62, '0');
    const Finding clash = StoreFindingAdapter::ofConflict(
        {.kind = "room-preset", .thing = "auto aim", .first = idOf(0xA1), .second = idOf(0x0B)});
    CHECK(lineOf(clash) ==
          "-:0:0 error definition.clash kind=room-preset thing=auto%20aim first=a1" + zeros +
              " second=0b" + zeros);
    checkVerdict(clash, Verdict::Refused);
}
