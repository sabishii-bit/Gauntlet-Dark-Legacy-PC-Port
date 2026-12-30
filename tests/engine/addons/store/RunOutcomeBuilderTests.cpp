#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountPlanBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/PackageMountBuilder.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

#include "LogCapture.h"

using namespace gdl;

namespace {

using Entries = std::vector<StoreEntry>;
using List = std::shared_ptr<const MountedAddonList>;
using Names = std::vector<std::string>;
using Problems = std::vector<EntryProblem>;
using States = std::vector<AddonRowState>;
using Warnings = std::vector<std::string>;

constexpr std::string_view kOlderOutcome = "package.unreadable";

PackageId idOf(u8 firstByte) {
    PackageId id;
    id.bytes.front() = firstByte;
    return id;
}

StoreEntry entryOf(std::string_view addon, u8 firstOfId, bool enabled = true) {
    StoreEntry entry(idOf(firstOfId), StoredAddonId::fromText(addon).value());
    entry.labels.api = 1;
    entry.labels.title = "A Title";
    entry.fileBytes = 1;
    entry.enabled = enabled;
    entry.state = StoredState::Installed;
    entry.lastRun = kOlderOutcome;
    return entry;
}

StoreEntry withLastRun(StoreEntry entry, std::string_view lastRun) {
    entry.lastRun = lastRun;
    return entry;
}

std::shared_ptr<const MountedAddon> mountedAs(std::string_view addon, const PackageId& id) {
    auto package = std::make_shared<AcceptedPackage>();
    package->facts.packageClass = PackageClass::Shared;
    package->facts.saveEffect = SaveEffect::Play;
    return std::make_shared<const MountedAddon>(MountedAddon{.id = id,
                                                             .addon = std::string(addon),
                                                             .origin = AddonOrigin::File,
                                                             .package = std::move(package),
                                                             .settingValues = {},
                                                             .parts = nullptr});
}

AddonFromAFolder folderOf(std::string_view addon, u8 firstOfId) {
    return {.mounted = mountedAs(addon, idOf(firstOfId)), .kinds = {"room-preset"}};
}

PackageMount mountOf(const StoreEntry& entry) {
    return {.entry = entry, .mounted = mountedAs(entry.addon.text(), entry.id)};
}

PackageMount refusalOf(StoreEntry entry, AddonCode code) {
    entry.problem = AddonCodeFlyweight::row(code).spelling;
    return {.entry = std::move(entry), .keptOutBy = code};
}

Names addonsOf(const List& list) {
    Names names;
    for (const AddonRow& row : list->rows) {
        names.push_back(row.addon);
    }
    return names;
}

States statesOf(const List& list) {
    States states;
    for (const AddonRow& row : list->rows) {
        states.push_back(row.state);
    }
    return states;
}

class Run {
public:
    explicit Run(Entries entries, std::optional<AddonFromAFolder> played = std::nullopt)
        : m_entries(std::move(entries)), m_outcome(played) {
        if (played.has_value()) {
            m_playedAddon = StoredAddonId::fromText(played->mounted->addon);
        }
    }

    void plan(const Problems& found = {}) {
        m_outcome.takeMode(StoreMode::Writer);
        m_outcome.takePlan(MountPlanBuilder::build(m_entries, found, m_playedAddon), m_entries);
    }
    void mount(usize place) {
        m_outcome.takeMount(mountOf(m_entries.at(place)), m_entries.at(place));
    }
    void refuse(usize place, AddonCode code) {
        m_outcome.takeMount(refusalOf(m_entries.at(place), code), m_entries.at(place));
    }
    StopOutcome stop(const PackageId& id, AddonCode code) {
        return m_outcome.takeStop(id, code, m_entries);
    }
    StopOutcome note(const PackageId& id, AddonCode code) {
        return m_outcome.takeNote(id, code, m_entries);
    }
    void show(const PackageId& id, std::optional<AddonCode> code) { m_outcome.showNote(id, code); }

    List list() const { return m_outcome.list(); }
    const AddonRow& row(usize place) const { return m_outcome.list()->rows.at(place); }
    const StoreEntry& entry(usize place) const { return m_entries.at(place); }
    const Entries& entries() const { return m_entries; }
    RunOutcomeBuilder& outcome() { return m_outcome; }

private:
    Entries m_entries;
    RunOutcomeBuilder m_outcome;
    std::optional<StoredAddonId> m_playedAddon;
};

constexpr std::array<u8, 5> kNotInPlay{1, 2, 3, 5, 8};

Run runWithRowsOfEveryState() {
    Run run({entryOf("arch", 1), entryOf("cave", 2), entryOf("dune", 3), entryOf("fern", 4),
             entryOf("gate", 5, false)});
    run.plan();
    run.refuse(1, AddonCode::PackageCorrupt);
    run.mount(2);
    run.stop(idOf(3), AddonCode::PackageChanged);
    run.mount(3);
    return run;
}

} // namespace

TEST_CASE("before the store is open the list has no mode and no rows and is not settled",
          "[addons][store]") {
    const List list = RunOutcomeBuilder().list();
    REQUIRE(list != nullptr);
    CHECK((*list == MountedAddonList{}));
    CHECK_FALSE(list->settled);
}

TEST_CASE("the list tells the mode of the store and why it cannot be used", "[addons][store]") {
    RunOutcomeBuilder outcome;
    outcome.takeMode(StoreMode::Waiting);
    CHECK((*outcome.list() == MountedAddonList{.mode = StoreMode::Waiting, .rows = {}}));
    outcome.takeMode(StoreMode::Unavailable, AddonCode::StoreBusy);
    CHECK((*outcome.list() == MountedAddonList{.mode = StoreMode::Unavailable,
                                               .modeCode = "store.busy",
                                               .settled = true,
                                               .rows = {}}));

    RunOutcomeBuilder withoutAStore;
    withoutAStore.takeMode(StoreMode::Empty);
    CHECK((*withoutAStore.list() ==
           MountedAddonList{.mode = StoreMode::Empty, .settled = true, .rows = {}}));
}

TEST_CASE("an open store is settled only when every planned add-on was looked at",
          "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2), entryOf("sand", 3)});
    run.outcome().takeMode(StoreMode::Writer);
    CHECK_FALSE(run.list()->settled);
    run.plan({{.id = idOf(2), .code = AddonCode::PackageNotLocal}});
    CHECK_FALSE(run.list()->settled);
    run.mount(0);
    CHECK_FALSE(run.list()->settled);
    run.refuse(2, AddonCode::PackageCorrupt);
    CHECK(run.list()->settled);

    Run nothingSwitchedOn({entryOf("walk", 1, false)});
    nothingSwitchedOn.plan();
    CHECK(nothingSwitchedOn.list()->settled);
    CHECK(nothingSwitchedOn.list()->rows.empty());
}

TEST_CASE("each planned entry has a row in the order of the list with what the entry says of it",
          "[addons][store]") {
    Entries entries{entryOf("walk", 9), entryOf("moon", 5, false), entryOf("sand", 7)};
    entries.at(2).labels.packageClass = PackageClass::Shared;
    entries.at(2).labels.kinds = {"room-preset", "stage-list"};
    entries.at(2).labels.saveEffect = SaveEffect::More;
    Run run(entries);
    run.plan();
    CHECK((run.list()->rows == std::vector<AddonRow>{{.id = idOf(9), .addon = "walk", .kinds = {}},
                                                     {.id = idOf(7),
                                                      .addon = "sand",
                                                      .packageClass = PackageClass::Shared,
                                                      .kinds = {"room-preset", "stage-list"},
                                                      .saveEffect = SaveEffect::More,
                                                      .state = AddonRowState::Pending}}));
}

TEST_CASE("a mounted add-on is in the list with what the check found and the entry has no outcome",
          "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2)});
    run.plan();
    PackageMount mount = mountOf(run.entry(1));
    mount.entry.labels.saveEffect = SaveEffect::Play;
    mount.entry.labels.kinds = {"stage-list"};
    mount.entry.intakeRevision = 7;
    const std::shared_ptr<const MountedAddon> addon = mount.mounted;
    Entries entries = run.entries();
    run.outcome().takeMount(mount, entries.at(1));

    CHECK((run.row(1) == AddonRow{.id = idOf(2),
                                  .addon = "moon",
                                  .kinds = {"stage-list"},
                                  .saveEffect = SaveEffect::Play,
                                  .state = AddonRowState::Mounted,
                                  .mounted = addon}));
    CHECK(run.row(0).state == AddonRowState::Pending);
    CHECK((entries.at(1) == withLastRun(mount.entry, "")));
    CHECK((entries.at(0) == run.entry(0)));
}

TEST_CASE("an add-on that is kept out has the same code in the list, as problem and as outcome",
          "[addons][store]") {
    Run run({entryOf("walk", 1)});
    run.plan();
    const StoreEntry before = run.entry(0);
    run.refuse(0, AddonCode::PackageCorrupt);
    CHECK(run.row(0).state == AddonRowState::LeftOut);
    CHECK(run.row(0).code == "package.corrupt");
    CHECK(run.row(0).mounted == nullptr);
    CHECK((run.entry(0) ==
           withLastRun(refusalOf(before, AddonCode::PackageCorrupt).entry, "package.corrupt")));
}

TEST_CASE("a file that went after the store was opened is an outcome and no problem of the entry",
          "[addons][store]") {
    Entries entries{entryOf("walk", 1)};
    RunOutcomeBuilder outcome;
    outcome.takeMode(StoreMode::Writer);
    outcome.takePlan({.mounts = {{.place = 0}}}, entries);
    outcome.takeMount({.entry = entries.at(0), .keptOutBy = AddonCode::PackageMissing},
                      entries.at(0));
    CHECK(outcome.list()->rows.at(0).code == "package.missing");
    CHECK(entries.at(0).lastRun == "package.missing");
    CHECK(entries.at(0).problem.empty());
}

TEST_CASE("an entry with a problem that this open found is left out from the start",
          "[addons][store]") {
    Entries entries{entryOf("walk", 1), entryOf("moon", 2)};
    entries.at(1).problem = "package.not-local";
    Run run(entries);
    run.plan({{.id = idOf(2), .code = AddonCode::PackageNotLocal}});
    CHECK(statesOf(run.list()) == States{AddonRowState::Pending, AddonRowState::LeftOut});
    CHECK(run.row(1).code == "package.not-local");
    CHECK((run.entry(1) == withLastRun(entries.at(1), "package.not-local")));
    CHECK((run.entry(0) == entries.at(0)));
}

TEST_CASE("an entry that is not planned loses the outcome of an earlier run", "[addons][store]") {
    Entries entries{entryOf("walk", 1, false), entryOf("moon", 2), entryOf("moon", 3),
                    entryOf("sand", 4)};
    entries.at(3).removing = true;
    Run run(entries);
    const Warnings warnings = test::warningsWhile([&run] { run.plan(); });
    CHECK(warnings.size() == 1);
    CHECK(addonsOf(run.list()) == Names{"moon"});
    CHECK((run.entry(0) == withLastRun(entries.at(0), "")));
    CHECK((run.entry(1) == entries.at(1)));
    CHECK((run.entry(2) == withLastRun(entries.at(2), "")));
    CHECK((run.entry(3) == withLastRun(entries.at(3), "")));
}

TEST_CASE("a mount that was stopped leaves the row and the older outcome", "[addons][store]") {
    Run run({entryOf("walk", 1)});
    run.plan();
    const Entries before = run.entries();
    const List list = run.list();
    Entries entries = before;
    run.outcome().takeMount({.entry = entryOf("walk", 1, false)}, entries.at(0));
    CHECK((entries == before));
    CHECK(run.list() == list);
    CHECK_FALSE(list->settled);
}

TEST_CASE("an add-on that stops is no longer in play and its entry gets the code",
          "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2)});
    run.plan();
    run.mount(0);
    run.mount(1);
    StopOutcome stopped = StopOutcome::Dropped;
    const Warnings warnings =
        test::warningsWhile([&] { stopped = run.stop(idOf(2), AddonCode::PackageChanged); });
    CHECK(stopped == StopOutcome::ListedAndNoted);
    CHECK(statesOf(run.list()) == States{AddonRowState::Mounted, AddonRowState::Stopped});
    CHECK(run.row(1).code == "package.changed");
    CHECK(run.row(1).mounted == nullptr);
    CHECK(run.list()->settled);
    CHECK(run.entry(1).lastRun == "package.changed");
    CHECK(run.entry(1).problem.empty());
    CHECK(run.entry(0).lastRun.empty());
    CHECK(warnings ==
          Warnings{"add-on moon (" + packageIdText(idOf(2)) + ") stopped: package.changed"});
}

TEST_CASE("the first stop of a run stands and a later one is only logged", "[addons][store]") {
    Run run({entryOf("walk", 1)});
    run.plan();
    run.mount(0);
    run.stop(idOf(1), AddonCode::PackageChanged);
    const List list = run.list();
    StopOutcome stopped = StopOutcome::ListedAndNoted;
    const Warnings warnings =
        test::warningsWhile([&] { stopped = run.stop(idOf(1), AddonCode::IntakeMemory); });
    CHECK(stopped == StopOutcome::Dropped);
    CHECK(run.list() == list);
    CHECK(run.entry(0).lastRun == "package.changed");
    CHECK(warnings ==
          Warnings{"add-on walk (" + packageIdText(idOf(1)) + ") stopped: intake.memory"});
}

TEST_CASE("a stop does not hide the code that kept an add-on out", "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2)});
    run.plan();
    run.refuse(0, AddonCode::PackageCorrupt);
    const Entries before = run.entries();
    const List list = run.list();
    CHECK(run.stop(idOf(1), AddonCode::PackageChanged) == StopOutcome::Dropped);
    CHECK(run.stop(idOf(2), AddonCode::PackageChanged) == StopOutcome::Dropped);
    CHECK(run.list() == list);
    CHECK((run.entries() == before));
}

TEST_CASE("a stop of a package that has no row is logged and dropped", "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2, false)});
    run.plan();
    run.mount(0);
    const Entries before = run.entries();
    const List list = run.list();
    StopOutcome stopped = StopOutcome::Listed;
    const Warnings warnings =
        test::warningsWhile([&] { stopped = run.stop(idOf(2), AddonCode::PackageChanged); });
    CHECK(stopped == StopOutcome::Dropped);
    CHECK(warnings == Warnings{"the package " + packageIdText(idOf(2)) +
                               " has no part in this run and cannot stop: package.changed"});
    CHECK(run.list() == list);
    CHECK((run.entries() == before));
}

TEST_CASE("a note says why a part of an add-on did not act and leaves the add-on in play",
          "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2)});
    run.plan();
    run.mount(0);
    run.mount(1);
    const Entries before = run.entries();
    const List list = run.list();
    StopOutcome noted = StopOutcome::Dropped;
    const Warnings warnings =
        test::warningsWhile([&] { noted = run.note(idOf(2), AddonCode::OpenName); });
    CHECK(noted == StopOutcome::ListedAndNoted);
    CHECK((run.entry(1) == withLastRun(before.at(1), "open.name")));
    CHECK((run.entry(0) == before.at(0)));
    CHECK(run.list() == list);
    CHECK(run.row(1).state == AddonRowState::Mounted);
    CHECK(run.row(1).mounted != nullptr);
    CHECK(run.row(1).code == std::nullopt);
    CHECK(run.row(1).note == std::nullopt);
    CHECK(warnings.empty());
}

TEST_CASE("the first note of a run stands and the next run begins without it", "[addons][store]") {
    Run run({entryOf("walk", 1)});
    run.plan();
    run.mount(0);
    CHECK(run.note(idOf(1), AddonCode::DefinitionClash) == StopOutcome::ListedAndNoted);
    const Entries before = run.entries();
    CHECK(run.note(idOf(1), AddonCode::OpenLoad) == StopOutcome::Dropped);
    CHECK(run.note(idOf(1), AddonCode::DefinitionClash) == StopOutcome::Dropped);
    CHECK((run.entries() == before));
    CHECK(run.entry(0).lastRun == "definition.clash");

    Run next(run.entries());
    next.plan();
    next.mount(0);
    CHECK(next.entry(0).lastRun.empty());
    CHECK(next.note(idOf(1), AddonCode::OpenLoad) == StopOutcome::ListedAndNoted);
    CHECK(next.entry(0).lastRun == "open.load");
}

TEST_CASE("a stop takes the place of a note and of the reason that the row shows",
          "[addons][store]") {
    Run run({entryOf("walk", 1)});
    run.plan();
    run.mount(0);
    run.note(idOf(1), AddonCode::OpenName);
    run.show(idOf(1), AddonCode::DefinitionClash);
    REQUIRE(run.row(0).note == "definition.clash");
    CHECK(run.stop(idOf(1), AddonCode::PackageChanged) == StopOutcome::ListedAndNoted);
    CHECK((run.list()->rows == std::vector<AddonRow>{{.id = idOf(1),
                                                      .addon = "walk",
                                                      .kinds = {},
                                                      .state = AddonRowState::Stopped,
                                                      .code = "package.changed"}}));
    CHECK(run.entry(0).lastRun == "package.changed");
    CHECK(run.note(idOf(1), AddonCode::OpenLoad) == StopOutcome::Dropped);
    CHECK(run.entry(0).lastRun == "package.changed");
}

TEST_CASE("a note is dropped while this process cannot write the store", "[addons][store]") {
    for (const StoreMode mode : {StoreMode::Empty, StoreMode::Waiting, StoreMode::Unavailable}) {
        INFO("mode " << static_cast<int>(mode));
        Run run({entryOf("walk", 1)});
        run.plan();
        run.mount(0);
        run.outcome().takeMode(mode);
        const Entries before = run.entries();
        const List list = run.list();
        CHECK(run.note(idOf(1), AddonCode::OpenName) == StopOutcome::Dropped);
        CHECK((run.entries() == before));
        CHECK(run.list() == list);
    }
}

TEST_CASE("a note of the played folder is not written to the same package in the store",
          "[addons][store]") {
    for (const bool enabled : {true, false}) {
        INFO("switched on " << enabled);
        Entries entries{entryOf("walk", 9, enabled)};
        entries.front().lastRun.clear();
        Run run(entries, folderOf("walk", 9));
        run.plan();
        CHECK(run.note(idOf(9), AddonCode::OpenName) == StopOutcome::Dropped);
        CHECK((run.entries() == entries));
        CHECK(run.row(0).state == AddonRowState::Mounted);
    }
}

TEST_CASE("a note of an add-on that is not in play is dropped", "[addons][store]") {
    Run run = runWithRowsOfEveryState();
    const List list = run.list();
    Entries entries = run.entries();
    for (StoreEntry& entry : entries) {
        entry.lastRun.clear();
    }
    const Entries before = entries;
    for (const u8 firstOfId : kNotInPlay) {
        INFO("package " << static_cast<int>(firstOfId));
        CHECK(run.outcome().takeNote(idOf(firstOfId), AddonCode::OpenName, entries) ==
              StopOutcome::Dropped);
    }
    CHECK((entries == before));
    CHECK(run.list() == list);
    CHECK(run.outcome().takeNote(idOf(4), AddonCode::OpenName, {}) == StopOutcome::Dropped);
    CHECK(run.outcome().takeNote(idOf(4), AddonCode::OpenName, entries) ==
          StopOutcome::ListedAndNoted);
}

TEST_CASE("the row of a mounted add-on shows the reason that holds now and its entry does not",
          "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2), entryOf("sand", 3)});
    run.plan();
    run.mount(0);
    run.mount(1);
    run.note(idOf(2), AddonCode::OpenName);
    const Entries before = run.entries();
    MountedAddonList expected = *run.list();
    REQUIRE_FALSE(expected.settled);
    for (const auto& [code, note] :
         {std::pair<std::optional<AddonCode>, std::optional<std::string>>{
              AddonCode::DefinitionClash, "definition.clash"},
          {AddonCode::OpenLoad, "open.load"},
          {std::nullopt, std::nullopt},
          {AddonCode::DefinitionSum, "definition.sum"}}) {
        INFO("reason " << note.value_or("none"));
        run.show(idOf(2), code);
        expected.rows.at(1).note = note;
        CHECK((*run.list() == expected));
        CHECK((run.entries() == before));
    }
    CHECK(run.entry(1).lastRun == "open.name");
}

TEST_CASE("a reason that the row shows already makes no new list", "[addons][store]") {
    Run run({entryOf("walk", 1)});
    run.plan();
    run.mount(0);
    const List withoutAReason = run.list();
    run.show(idOf(1), std::nullopt);
    CHECK(run.list() == withoutAReason);

    run.show(idOf(1), AddonCode::DefinitionClash);
    const List withAReason = run.list();
    CHECK(withAReason != withoutAReason);
    run.show(idOf(1), AddonCode::DefinitionClash);
    CHECK(run.list() == withAReason);
}

TEST_CASE("only the row of a mounted add-on takes a reason that holds now", "[addons][store]") {
    Run run = runWithRowsOfEveryState();
    REQUIRE(statesOf(run.list()) == States{AddonRowState::Pending, AddonRowState::LeftOut,
                                           AddonRowState::Stopped, AddonRowState::Mounted});
    const List list = run.list();
    for (const u8 firstOfId : kNotInPlay) {
        INFO("package " << static_cast<int>(firstOfId));
        run.show(idOf(firstOfId), AddonCode::OpenName);
        CHECK(run.list() == list);
        run.show(idOf(firstOfId), std::nullopt);
        CHECK(run.list() == list);
    }
}

TEST_CASE("the row of a played folder shows a reason in every mode of the store",
          "[addons][store]") {
    RunOutcomeBuilder outcome(folderOf("evening-walk", 9));
    outcome.showNote(idOf(9), AddonCode::OpenName);
    CHECK(outcome.list()->rows.at(0).note == "open.name");
    for (const StoreMode mode :
         {StoreMode::Empty, StoreMode::Waiting, StoreMode::Writer, StoreMode::Unavailable}) {
        INFO("mode " << static_cast<int>(mode));
        outcome.takeMode(mode);
        CHECK(outcome.list()->rows.at(0).note == "open.name");
        outcome.showNote(idOf(9), std::nullopt);
        CHECK(outcome.list()->rows.at(0).note == std::nullopt);
        outcome.showNote(idOf(9), AddonCode::OpenName);
        CHECK(outcome.list()->rows.at(0).note == "open.name");
        CHECK(outcome.list()->rows.at(0).state == AddonRowState::Mounted);
    }
}

TEST_CASE("every code can be stored as the outcome of a run", "[addons][store]") {
    for (const AddonCodeRow& code : AddonCodeFlyweight::rows()) {
        INFO(code.spelling);
        Entries entries{entryOf("walk", 1)};
        RunOutcomeBuilder outcome;
        outcome.takePlan({.mounts = {{.place = 0, .problem = code.code}}}, entries);
        CHECK(entries.at(0).lastRun == code.spelling);
        CHECK(entries.at(0).keepsItsLimits());
    }
}

TEST_CASE("a list that was handed out never changes", "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2), entryOf("sand", 3)},
            folderOf("evening-walk", 9));
    std::vector<List> handedOut;
    std::vector<MountedAddonList> pictures;
    const auto handOut = [&] {
        handedOut.push_back(run.list());
        pictures.push_back(*handedOut.back());
    };
    handOut();
    run.outcome().takeMode(StoreMode::Waiting);
    handOut();
    run.plan();
    handOut();
    run.mount(0);
    handOut();
    run.refuse(1, AddonCode::PackageCorrupt);
    handOut();
    run.mount(2);
    handOut();
    run.show(idOf(1), AddonCode::OpenName);
    handOut();
    run.show(idOf(1), std::nullopt);
    handOut();
    run.show(idOf(1), AddonCode::DefinitionClash);
    handOut();
    run.stop(idOf(1), AddonCode::PackageChanged);
    handOut();
    run.stop(idOf(9), AddonCode::PackageChanged);
    handOut();
    run.outcome().takeMode(StoreMode::Unavailable, AddonCode::StoreLockMoved);

    for (usize stage = 0; stage < handedOut.size(); ++stage) {
        INFO("stage " << stage);
        CHECK((*handedOut.at(stage) == pictures.at(stage)));
        CHECK((*handedOut.at(stage) != *run.list()));
    }
    const std::shared_ptr<const MountedAddon> stillInPlay = handedOut.at(3)->rows.at(0).mounted;
    REQUIRE(stillInPlay != nullptr);
    CHECK(stillInPlay->addon == "walk");
}

TEST_CASE("an add-on that is played from a folder is mounted in every mode of the store",
          "[addons][store]") {
    const AddonFromAFolder played = folderOf("evening-walk", 9);
    const std::vector<AddonRow> rows{{.id = idOf(9),
                                      .addon = "evening-walk",
                                      .packageClass = PackageClass::Shared,
                                      .kinds = {"room-preset"},
                                      .saveEffect = SaveEffect::Play,
                                      .state = AddonRowState::Mounted,
                                      .mounted = played.mounted}};
    RunOutcomeBuilder outcome(played);
    CHECK((outcome.list()->rows == rows));
    for (const StoreMode mode :
         {StoreMode::Empty, StoreMode::Waiting, StoreMode::Writer, StoreMode::Unavailable}) {
        outcome.takeMode(mode);
        CHECK((outcome.list()->rows == rows));
    }
}

TEST_CASE("an add-on that is played from a folder stands in the place of the one it replaces",
          "[addons][store]") {
    const Entries entries{entryOf("walk", 1), entryOf("moon", 2, false), entryOf("sand", 3),
                          entryOf("arch", 4)};
    for (const auto& [replaced, expected] :
         {std::pair{"walk", Names{"walk", "sand", "arch"}},
          std::pair{"sand", Names{"walk", "sand", "arch"}},
          std::pair{"arch", Names{"walk", "sand", "arch"}},
          std::pair{"moon", Names{"walk", "sand", "arch", "moon"}},
          std::pair{"dune", Names{"walk", "sand", "arch", "dune"}}}) {
        INFO(replaced);
        Run run(entries, folderOf(replaced, 9));
        run.plan();
        CHECK(addonsOf(run.list()) == expected);
        const auto played = std::ranges::find(run.list()->rows, idOf(9), &AddonRow::id);
        REQUIRE(played != run.list()->rows.end());
        CHECK(played->addon == replaced);
    }
}

TEST_CASE("the entry that a played folder replaces keeps the outcome of its last run",
          "[addons][store]") {
    const Entries entries{entryOf("walk", 1), entryOf("moon", 2)};
    Run run(entries, folderOf("walk", 9));
    run.plan();
    run.mount(1);
    CHECK(run.stop(idOf(9), AddonCode::PackageChanged) == StopOutcome::Listed);
    CHECK(statesOf(run.list()) == States{AddonRowState::Stopped, AddonRowState::Mounted});
    CHECK((run.entry(0) == entries.at(0)));
}

TEST_CASE("a stop of the played folder is not written to the same package in the store",
          "[addons][store]") {
    for (const bool enabled : {true, false}) {
        INFO("switched on " << enabled);
        Run run({entryOf("walk", 9, enabled)}, folderOf("walk", 9));
        run.plan();
        const Entries before = run.entries();
        CHECK(run.stop(idOf(9), AddonCode::PackageChanged) == StopOutcome::Listed);
        CHECK(run.row(0).state == AddonRowState::Stopped);
        CHECK((run.entries() == before));
    }
}

TEST_CASE("a played folder that stopped before the store was open stays stopped",
          "[addons][store]") {
    Run run({entryOf("moon", 2)}, folderOf("walk", 9));
    run.outcome().takeMode(StoreMode::Waiting);
    CHECK(run.stop(idOf(9), AddonCode::PackageChanged) == StopOutcome::Listed);
    run.plan();
    CHECK(addonsOf(run.list()) == Names{"moon", "walk"});
    CHECK(run.row(1).state == AddonRowState::Stopped);
    CHECK(run.row(1).code == "package.changed");
}

TEST_CASE("a store that is lost during the pass ends the waiting and changes no entry",
          "[addons][store]") {
    Run run({entryOf("walk", 1), entryOf("moon", 2), entryOf("sand", 3)});
    run.plan();
    run.mount(0);
    run.refuse(1, AddonCode::PackageCorrupt);
    const Entries before = run.entries();
    run.outcome().takeMode(StoreMode::Unavailable, AddonCode::StoreLockMoved);
    CHECK(statesOf(run.list()) ==
          States{AddonRowState::Mounted, AddonRowState::LeftOut, AddonRowState::LeftOut});
    CHECK(run.row(1).code == "package.corrupt");
    CHECK(run.row(2).code == "store.lock-moved");
    CHECK(run.list()->settled);
    CHECK((run.entries() == before));

    run.mount(2);
    CHECK(run.row(2).state == AddonRowState::LeftOut);
    CHECK(run.stop(idOf(1), AddonCode::PackageChanged) == StopOutcome::Listed);
    CHECK(run.row(0).state == AddonRowState::Stopped);
    CHECK((run.entries() == before));
}

TEST_CASE("an add-on that is still running when the game ends has no outcome", "[addons][store]") {
    Entries entries{entryOf("walk", 1)};
    {
        RunOutcomeBuilder outcome;
        outcome.takeMode(StoreMode::Writer);
        outcome.takePlan({.mounts = {{.place = 0}}}, entries);
        outcome.takeMount(mountOf(entries.at(0)), entries.at(0));
    }
    CHECK(entries.at(0).lastRun.empty());
    CHECK(entries.at(0).problem.empty());
}
