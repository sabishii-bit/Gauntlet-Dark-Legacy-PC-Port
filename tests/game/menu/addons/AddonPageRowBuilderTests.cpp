#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/store/MountPlanBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/PackageMountBuilder.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageLimits.h"
#include "game/menu/addons/AddonPageRowBuilder.h"

using namespace gdl;
using gdl::game::AddonKindCatalogFactory;
using gdl::game::AddonPageContent;
using gdl::game::AddonPageKind;
using gdl::game::AddonPageLimits;
using gdl::game::AddonPageLine;
using gdl::game::AddonPageRow;
using gdl::game::AddonPageRowBuilder;
using gdl::game::AddonPageRunLine;
using gdl::game::AddonPageSaves;

namespace {

using Codes = std::vector<std::optional<std::string>>;
using Entries = std::vector<StoreEntry>;
using Kinds = std::vector<AddonPageKind>;
using Lines = std::vector<AddonPageRunLine>;
using Marks = std::vector<bool>;
using Names = std::vector<std::string>;
using Rows = std::vector<AddonRow>;
using States = std::vector<AddonRowState>;

PackageId idOf(u8 firstByte) {
    PackageId id;
    id.bytes.front() = firstByte;
    return id;
}

StoreEntry entryOf(std::string_view addon, u8 firstOfId) {
    StoreEntry entry(idOf(firstOfId), StoredAddonId::fromText(addon).value());
    entry.labels.kinds = {"stage-list"};
    entry.labels.saveEffect = SaveEffect::Play;
    entry.enabled = true;
    entry.state = StoredState::Installed;
    return entry;
}

std::shared_ptr<const MountedAddon> mountedAs(std::string_view addon, const PackageId& id) {
    return std::make_shared<const MountedAddon>(
        MountedAddon{.id = id,
                     .addon = std::string(addon),
                     .origin = AddonOrigin::File,
                     .package = std::make_shared<const AcceptedPackage>(),
                     .settingValues = {},
                     .parts = nullptr});
}

AddonFromAFolder folderOf(std::string_view addon, u8 firstOfId) {
    return {.mounted = mountedAs(addon, idOf(firstOfId)), .kinds = {"room-preset"}};
}

void mount(RunOutcomeBuilder& run, StoreEntry& entry) {
    run.takeMount(PackageMount{.entry = entry, .mounted = mountedAs(entry.addon.text(), entry.id)},
                  entry);
}

AddonRow addonRow(std::string_view addon, AddonRowState state = AddonRowState::Pending,
                  std::optional<std::string> code = std::nullopt) {
    return {.id = {},
            .addon = std::string(addon),
            .kinds = {},
            .state = state,
            .code = std::move(code)};
}

AddonRow notedRow(std::string_view addon, AddonRowState state, std::string note,
                  std::optional<std::string> code = std::nullopt) {
    AddonRow row = addonRow(addon, state, std::move(code));
    row.note = std::move(note);
    return row;
}

AddonPageContent contentOf(const RunOutcomeBuilder& run) {
    return AddonPageRowBuilder::contentOf(run.list().get());
}

AddonPageContent contentOf(Rows rows) {
    const MountedAddonList list{
        .mode = StoreMode::Writer, .settled = true, .rows = std::move(rows)};
    return AddonPageRowBuilder::contentOf(&list);
}

AddonPageRow pageRowOf(AddonRow row) {
    return contentOf(Rows{std::move(row)}).rows.at(0);
}

Kinds kindsOf(Names names) {
    AddonRow row = addonRow("night-watch");
    row.kinds = std::move(names);
    return pageRowOf(std::move(row)).kinds;
}

Names addonsOf(const AddonPageContent& content) {
    Names names;
    for (const AddonPageRow& row : content.rows) {
        names.push_back(row.addon);
    }
    return names;
}

States statesOf(const AddonPageContent& content) {
    States states;
    for (const AddonPageRow& row : content.rows) {
        states.push_back(row.state);
    }
    return states;
}

Codes codesOf(const AddonPageContent& content) {
    Codes codes;
    for (const AddonPageRow& row : content.rows) {
        codes.push_back(row.code);
    }
    return codes;
}

Marks marksOf(const AddonPageContent& content) {
    Marks marks;
    for (const AddonPageRow& row : content.rows) {
        marks.push_back(row.needsAttention);
    }
    return marks;
}

struct StoreCondition {
    std::optional<StoreMode> mode;
    bool settled = false;
    std::optional<AddonPageLine> withoutRows;
    std::optional<AddonPageLine> withARow;
};

Lines linesOf(const std::optional<AddonPageLine>& line) {
    return line.has_value() ? Lines{{.line = *line}} : Lines{};
}

} // namespace

TEST_CASE("every add-on of a run has one row, in the order of the list",
          "[game][menu][addon-page]") {
    const AddonPageContent content =
        contentOf(Rows{addonRow("sand-storm"), addonRow("calm-room"), addonRow("night-watch")});
    CHECK(addonsOf(content) == Names{"sand-storm", "calm-room", "night-watch"});
}

TEST_CASE("each state of an add-on comes through", "[game][menu][addon-page]") {
    using enum AddonRowState;
    const AddonPageContent content =
        contentOf(Rows{addonRow("one", Pending), addonRow("two", Mounted),
                       addonRow("three", LeftOut), addonRow("four", Stopped)});
    CHECK(statesOf(content) == States{Pending, Mounted, LeftOut, Stopped});
}

TEST_CASE("the code of a row that was left out or stopped is shown, and that of no other row",
          "[game][menu][addon-page]") {
    using enum AddonRowState;
    const AddonPageContent content = contentOf(Rows{addonRow("one", Pending, "package.missing"),
                                                    addonRow("two", Mounted, "package.unreadable"),
                                                    addonRow("three", LeftOut, "package.corrupt"),
                                                    addonRow("four", Stopped, "package.changed")});
    CHECK(codesOf(content) ==
          Codes{std::nullopt, std::nullopt, "package.corrupt", "package.changed"});
}

TEST_CASE("a loaded add-on shows the reason that holds now, and is not counted as left out",
          "[game][menu][addon-page]") {
    const AddonPageContent content =
        contentOf(Rows{notedRow("night-watch", AddonRowState::Mounted, "definition.clash")});
    CHECK(content == AddonPageContent{.lines = {},
                                      .rows = {{.addon = "night-watch",
                                                .state = AddonRowState::Mounted,
                                                .kinds = {},
                                                .saves = AddonPageSaves::AsUsual,
                                                .code = "definition.clash",
                                                .needsAttention = true}},
                                      .notLoaded = 0});
}

TEST_CASE("a loaded add-on without a reason shows none and needs no look",
          "[game][menu][addon-page]") {
    const AddonPageRow row = pageRowOf(addonRow("night-watch", AddonRowState::Mounted));
    CHECK(row.state == AddonRowState::Mounted);
    CHECK(row.code == std::nullopt);
    CHECK_FALSE(row.needsAttention);
}

TEST_CASE("the reason that holds now is shown on a loaded row and on no other",
          "[game][menu][addon-page]") {
    using enum AddonRowState;
    const AddonPageContent withCodes =
        contentOf(Rows{notedRow("one", Pending, "definition.sum", "package.missing"),
                       notedRow("two", Mounted, "definition.sum", "package.unreadable"),
                       notedRow("three", LeftOut, "definition.sum", "package.corrupt"),
                       notedRow("four", Stopped, "definition.sum", "package.changed")});
    CHECK(codesOf(withCodes) ==
          Codes{std::nullopt, "definition.sum", "package.corrupt", "package.changed"});
    CHECK(marksOf(withCodes) == Marks{false, true, true, true});
    CHECK(withCodes.notLoaded == 2);

    const AddonPageContent withoutCodes = contentOf(
        Rows{notedRow("one", Pending, "open.name"), notedRow("two", Mounted, "open.name"),
             notedRow("three", LeftOut, "open.name"), notedRow("four", Stopped, "open.name")});
    CHECK(codesOf(withoutCodes) == Codes{std::nullopt, "open.name", std::nullopt, std::nullopt});
}

TEST_CASE("every code that the game can tell comes through as it is spelled",
          "[game][menu][addon-page]") {
    const std::span<const AddonCodeRow> codes = AddonCodeFlyweight::rows();
    REQUIRE_FALSE(codes.empty());
    usize longest = 0;
    for (const AddonCodeRow& code : codes) {
        CAPTURE(code.spelling);
        const std::string spelling(code.spelling);
        CHECK(pageRowOf(addonRow("night-watch", AddonRowState::LeftOut, spelling)).code ==
              spelling);
        CHECK(pageRowOf(notedRow("night-watch", AddonRowState::Mounted, spelling)).code ==
              spelling);
        longest = std::max(longest, spelling.size());
    }
    CHECK(longest == AddonPageLimits::kLongestCode);
}

TEST_CASE("the kinds stand in the order of their numbers", "[game][menu][addon-page]") {
    using enum AddonPageKind;
    CHECK(kindsOf({"room-preset", "stage-list"}) == Kinds{StageList, RoomPreset});
    CHECK(kindsOf({"stage-list", "room-preset"}) == Kinds{StageList, RoomPreset});
    CHECK(kindsOf({"stage-list"}) == Kinds{StageList});
    CHECK(kindsOf({"room-preset"}) == Kinds{RoomPreset});
    CHECK(kindsOf({}).empty());
    CHECK(kindsOf({"room-preset", "stage-list", "room-preset"}) == Kinds{StageList, RoomPreset});
}

TEST_CASE("the page knows exactly the kinds that the game ships", "[game][menu][addon-page]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    std::vector<PackageKind> kinds(catalog.all().begin(), catalog.all().end());
    std::ranges::sort(kinds, {}, &PackageKind::number);
    Kinds shipped;
    for (const PackageKind& kind : kinds) {
        CAPTURE(kind.name);
        const Kinds known = kindsOf({std::string(kind.name)});
        CHECK(known.size() == (kind.shipped ? 1U : 0U));
        shipped.insert(shipped.end(), known.begin(), known.end());
    }
    CHECK(shipped == Kinds{AddonPageKind::StageList, AddonPageKind::RoomPreset});
}

TEST_CASE("an add-on that a run saves with as usual says so", "[game][menu][addon-page]") {
    const auto savesWith = [](SaveEffect effect) {
        AddonRow row = addonRow("night-watch");
        row.saveEffect = effect;
        return pageRowOf(std::move(row)).saves;
    };
    CHECK(savesWith(SaveEffect::None) == AddonPageSaves::AsUsual);
    CHECK(savesWith(SaveEffect::Play) == AddonPageSaves::AsUsual);
    CHECK(savesWith(SaveEffect::More) == std::nullopt);
}

TEST_CASE("one line tells what the store is doing", "[game][menu][addon-page]") {
    using enum AddonPageLine;
    const std::vector<StoreCondition> conditions{
        {.mode = std::nullopt, .settled = false, .withoutRows = Loading, .withARow = Loading},
        {.mode = StoreMode::Writer, .settled = false, .withoutRows = Loading, .withARow = Loading},
        {.mode = StoreMode::Waiting, .settled = false, .withoutRows = Waiting, .withARow = Waiting},
        {.mode = StoreMode::Unavailable,
         .settled = true,
         .withoutRows = Unavailable,
         .withARow = Unavailable},
        {.mode = StoreMode::Writer,
         .settled = true,
         .withoutRows = NoneOn,
         .withARow = std::nullopt},
        {.mode = StoreMode::Empty,
         .settled = true,
         .withoutRows = NoneOn,
         .withARow = std::nullopt},
    };
    for (usize place = 0; place < conditions.size(); ++place) {
        CAPTURE(place);
        const StoreCondition& condition = conditions.at(place);
        MountedAddonList list{.mode = condition.mode, .settled = condition.settled, .rows = {}};
        CHECK(AddonPageRowBuilder::contentOf(&list).lines == linesOf(condition.withoutRows));
        list.rows.push_back(addonRow("night-watch", AddonRowState::Mounted));
        const AddonPageContent content = AddonPageRowBuilder::contentOf(&list);
        CHECK(content.lines == linesOf(condition.withARow));
        CHECK(content.rows.size() == 1);
    }
}

TEST_CASE("the reason of a store that cannot be used stands on its line and on no other",
          "[game][menu][addon-page]") {
    const MountedAddonList unavailable{
        .mode = StoreMode::Unavailable, .modeCode = "store.busy", .settled = true, .rows = {}};
    CHECK(AddonPageRowBuilder::contentOf(&unavailable).lines ==
          Lines{{.line = AddonPageLine::Unavailable, .code = "store.busy"}});

    const MountedAddonList waiting{
        .mode = StoreMode::Waiting, .modeCode = "store.busy", .rows = {}};
    CHECK(AddonPageRowBuilder::contentOf(&waiting).lines ==
          Lines{{.line = AddonPageLine::Waiting}});
}

TEST_CASE("a run without a list has no rows", "[game][menu][addon-page]") {
    const AddonPageContent content = AddonPageRowBuilder::contentOf(nullptr);
    CHECK(content.lines == Lines{{.line = AddonPageLine::NoneOn}});
    CHECK(content.rows.empty());
    CHECK(content.notLoaded == 0);
}

TEST_CASE("an add-on that needs a look is marked, and those that were left out or stopped are "
          "counted",
          "[game][menu][addon-page]") {
    using enum AddonRowState;
    const AddonPageContent content =
        contentOf(Rows{addonRow("one", Pending), addonRow("two", Mounted),
                       addonRow("three", LeftOut, "package.corrupt"), addonRow("four", LeftOut),
                       addonRow("five", Stopped, "package.changed"), addonRow("six", Mounted)});
    CHECK(marksOf(content) == Marks{false, false, true, true, true, false});
    CHECK(content.notLoaded == 3);
}

TEST_CASE("the package id and the class of an add-on change nothing on the page",
          "[game][menu][addon-page]") {
    const AddonRow row{.id = idOf(1),
                       .addon = "night-watch",
                       .packageClass = PackageClass::Local,
                       .kinds = {"stage-list"}};
    AddonRow other = row;
    other.id = idOf(2);
    other.packageClass = PackageClass::Shared;
    CHECK(pageRowOf(row) == pageRowOf(other));
}

TEST_CASE("an add-on played from a folder has a row like any other", "[game][menu][addon-page]") {
    const AddonPageRow played{.addon = "calm-room",
                              .state = AddonRowState::Mounted,
                              .kinds = {AddonPageKind::RoomPreset},
                              .saves = AddonPageSaves::AsUsual};

    RunOutcomeBuilder withoutAStore(folderOf("calm-room", 9));
    CHECK(contentOf(withoutAStore) ==
          AddonPageContent{.lines = {{.line = AddonPageLine::Loading}}, .rows = {played}});
    withoutAStore.takeMode(StoreMode::Empty);
    CHECK(contentOf(withoutAStore) == AddonPageContent{.lines = {}, .rows = {played}});

    RunOutcomeBuilder besideALostStore(folderOf("calm-room", 9));
    besideALostStore.takeMode(StoreMode::Unavailable, AddonCode::StoreBusy);
    CHECK(contentOf(besideALostStore) ==
          AddonPageContent{.lines = {{.line = AddonPageLine::Unavailable, .code = "store.busy"}},
                           .rows = {played}});

    RunOutcomeBuilder inThePlaceOfAnInstalledOne(folderOf("calm-room", 9));
    Entries entries{entryOf("sand-storm", 1), entryOf("calm-room", 2), entryOf("night-watch", 3)};
    inThePlaceOfAnInstalledOne.takeMode(StoreMode::Writer);
    inThePlaceOfAnInstalledOne.takePlan(
        MountPlanBuilder::build(entries, {}, StoredAddonId::fromText("calm-room")), entries);
    const AddonPageContent content = contentOf(inThePlaceOfAnInstalledOne);
    CHECK(addonsOf(content) == Names{"sand-storm", "calm-room", "night-watch"});
    CHECK(content.rows.at(1) == played);
}

TEST_CASE("an add-on that stops changes its row and no other", "[game][menu][addon-page]") {
    Entries entries{entryOf("night-watch", 1), entryOf("sand-storm", 2)};
    RunOutcomeBuilder run;
    run.takeMode(StoreMode::Writer);
    run.takePlan(MountPlanBuilder::build(entries, {}), entries);
    mount(run, entries.at(0));
    mount(run, entries.at(1));
    AddonPageContent expected = contentOf(run);
    REQUIRE(statesOf(expected) == States{AddonRowState::Mounted, AddonRowState::Mounted});

    run.takeStop(idOf(2), AddonCode::PackageChanged, entries);
    expected.rows.at(1).state = AddonRowState::Stopped;
    expected.rows.at(1).code = "package.changed";
    expected.rows.at(1).needsAttention = true;
    expected.notLoaded = 1;
    CHECK(contentOf(run) == expected);
}

TEST_CASE("a loaded add-on shows a reason for as long as the run holds it",
          "[game][menu][addon-page]") {
    Entries entries{entryOf("night-watch", 1), entryOf("sand-storm", 2)};
    RunOutcomeBuilder run;
    run.takeMode(StoreMode::Writer);
    run.takePlan(MountPlanBuilder::build(entries, {}), entries);
    mount(run, entries.at(0));
    mount(run, entries.at(1));
    const AddonPageContent withoutAReason = contentOf(run);
    AddonPageContent expected = withoutAReason;
    expected.rows.at(1).needsAttention = true;

    run.showNote(idOf(2), AddonCode::DefinitionClash);
    expected.rows.at(1).code = "definition.clash";
    CHECK(contentOf(run) == expected);

    run.showNote(idOf(2), AddonCode::DefinitionSum);
    expected.rows.at(1).code = "definition.sum";
    CHECK(contentOf(run) == expected);

    run.showNote(idOf(2), std::nullopt);
    CHECK(contentOf(run) == withoutAReason);
}

TEST_CASE("the store lost during the reading leaves the rows it had not reached out",
          "[game][menu][addon-page]") {
    Entries entries{entryOf("night-watch", 1), entryOf("sand-storm", 2)};
    RunOutcomeBuilder run;
    run.takeMode(StoreMode::Writer);
    run.takePlan(MountPlanBuilder::build(entries, {}), entries);
    mount(run, entries.at(0));
    run.takeMode(StoreMode::Unavailable, AddonCode::StoreBusy);

    const AddonPageContent content = contentOf(run);
    CHECK(statesOf(content) == States{AddonRowState::Mounted, AddonRowState::LeftOut});
    CHECK(codesOf(content) == Codes{std::nullopt, "store.busy"});
    CHECK(content.lines == Lines{{.line = AddonPageLine::Unavailable, .code = "store.busy"}});
    CHECK(content.notLoaded == 1);
}
