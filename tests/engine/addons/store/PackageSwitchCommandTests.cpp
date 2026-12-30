#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EnableConflictStrategy.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PackageSwitchCommand.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"

#include "game/addons/RoomPresetClashStrategy.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;

namespace {

using Switching = Expected<SwitchedPackage, PackageSwitchRefusal>;
using Pair = std::pair<std::string, std::string>;

constexpr bool kOn = true;
constexpr bool kOff = false;

PackageId idOf(const SamplePackage& package) {
    return PackageIdTextAdapter::fromText(package.id).value();
}

SwitchedPackage changed(const SamplePackage& package) {
    return {.id = idOf(package), .changed = true};
}

SamplePackage quietRoom() {
    test::HostilePackageBuilder builder;
    builder.part("addon.json",
                 R"({"format":1,"id":"quiet","version":[1,0,0],"api":1,"draft":1,)"
                 R"("title":"Lantern Room","uses":[],"provides":[{"kind":"room-preset",)"
                 R"("name":"rules","auto-aim":false}]})");
    SamplePackage package{.addon = "quiet", .version = 0, .bytes = builder.build().bytes, .id = {}};
    package.id =
        test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(package.bytes).build().id);
    return package;
}

void leaveAProblem(SampleEntry& entry) {
    entry.problem = "package.corrupt";
}

class ClashTableStrategy final : public EnableConflictStrategy {
public:
    ClashTableStrategy& clash(const SamplePackage& one, const SamplePackage& other) {
        m_clashes.emplace_back(one.addon, other.addon);
        m_clashes.emplace_back(other.addon, one.addon);
        return *this;
    }
    const std::vector<Pair>& asked() const { return m_asked; }

    std::optional<EnableConflict> conflictOf(const StoreEntry& earlier,
                                             const StoreEntry& later) const override {
        m_asked.emplace_back(earlier.addon.text(), later.addon.text());
        if (!std::ranges::contains(m_clashes, m_asked.back())) {
            return std::nullopt;
        }
        return between(earlier.id, later.id);
    }

    static EnableConflict between(const PackageId& first, const PackageId& second) {
        return {.kind = "table", .thing = "row", .first = first, .second = second};
    }

private:
    std::vector<Pair> m_clashes;
    mutable std::vector<Pair> m_asked;
};

class SwitchingStore : public test::opened::OpenedStoreFixture {
public:
    SwitchingStore() : OpenedStoreFixture("package-switch") {}

    ClashTableStrategy& table() { return m_table; }

    OpenStore& opened() {
        if (m_opened == nullptr) {
            m_opened = open().store;
            REQUIRE(m_opened != nullptr);
            m_callsBefore = disk().calls().size();
        }
        return *m_opened;
    }
    void close() { m_opened.reset(); }

    Switching turn(std::string_view word, bool enabled) {
        return PackageSwitchCommand(opened(), m_table)
            .execute({.package = word, .enabled = enabled});
    }
    Switching turn(const SamplePackage& package, bool enabled) { return turn(package.id, enabled); }

    PackageSwitchRefusal refusalThatChangesNothing(const SamplePackage& package, bool enabled) {
        const StoreIndexMemento index = opened().index();
        const FolderSnapshot before = picture();
        const Switching refused = turn(package, enabled);
        CHECK(picture() == before);
        CHECK(opened().index() == index);
        REQUIRE_FALSE(refused.has_value());
        return refused.error();
    }

    std::vector<StoreCall> callsOfTheAct() {
        std::vector<StoreCall> calls;
        std::copy(disk().calls().begin() + static_cast<std::ptrdiff_t>(m_callsBefore),
                  disk().calls().end(), std::back_inserter(calls));
        return calls;
    }
    std::vector<std::string> replacements() {
        std::vector<std::string> names;
        for (const StoreCall& call : callsOfTheAct()) {
            if (call.kind == StoreCallKind::Replace) {
                names.push_back(call.target.value().generic_string());
            }
        }
        return names;
    }
    bool hasTouchedAPackage() {
        return std::ranges::any_of(callsOfTheAct(), [](const StoreCall& call) {
            return call.name.generic_string().starts_with("packages") ||
                   call.name.generic_string().starts_with("received");
        });
    }

    Names wordsOfTheEarlierList() const { return wordsOf(readingOf(text(kEarlier)).index); }

    Names wordsAfterTheListIsLost() {
        close();
        std::filesystem::remove(root() / kIndex);
        opened();
        return words();
    }

private:
    ClashTableStrategy m_table;
    std::unique_ptr<OpenStore> m_opened;
    usize m_callsBefore = 0;
};

template <class Refusal> Refusal told(const PackageSwitchRefusal& refusal) {
    REQUIRE(std::holds_alternative<Refusal>(refusal));
    return std::get<Refusal>(refusal);
}

} // namespace

TEST_CASE("an add-on of either state is switched on after its file was proven whole",
          "[addons][store]") {
    const std::string state = GENERATE("installed", "received");
    const std::string folder = state == "installed" ? "packages" : "received";
    CAPTURE(state);
    SwitchingStore store;
    std::vector<IntakeDepth> depths;
    const PackageJudge judge = store.judge().judge;
    store.judge().judge = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
        depths.push_back(depth);
        return judge(source, depth, id);
    };
    SampleEntry entry = entryOf(walk(), settle);
    entry.state = state;
    entry.enabled = false;
    entry.lastRun = "ok";
    store.builder().installed(cave()).entry(entry).package(folder, walk()).received(lamp());
    StoreIndexMemento expected = store.opened().index();
    expected.entries.at(1).enabled = true;

    const Switching done = store.turn(walk(), kOn);
    REQUIRE(done.has_value());
    CHECK(*done == changed(walk()));
    CHECK(depths == std::vector{IntakeDepth::Full});
    CHECK(store.list() == expected);
    CHECK(store.opened().index() == expected);
    CHECK(store.replacements() == Names{"index.json"});
    CHECK(store.has(in(folder, walk())));
    store.close();
    CHECK(store.open().store != nullptr);
    CHECK(store.opensUnchanged());
    CHECK(store.list() == expected);
}

TEST_CASE("an add-on that stands as it is wanted is neither read nor published",
          "[addons][store]") {
    const bool enabled = GENERATE(kOn, kOff);
    CAPTURE(enabled);
    SwitchingStore store;
    store.builder()
        .entry(entryOf(walk(), [&](SampleEntry& entry) { entry.enabled = enabled; }))
        .package("packages", withOtherBytes(walk()));
    store.opened();
    const Switching done = store.turn(walk(), enabled);
    REQUIRE(done.has_value());
    CHECK(*done == SwitchedPackage{.id = idOf(walk())});
    CHECK(store.callsOfTheAct().empty());
    CHECK(store.table().asked().empty());
}

TEST_CASE("only the whole id of an add-on in the list is switched", "[addons][store]") {
    const bool enabled = GENERATE(kOn, kOff);
    const std::string word = GENERATE(as<std::string>(), cave().id, "walk", walk().id.substr(1),
                                      walk().id + "0", walk().fileName());
    CAPTURE(enabled, word);
    SwitchingStore store;
    store.builder()
        .entry(entryOf(walk(), [&](SampleEntry& entry) { entry.enabled = !enabled; }))
        .package("packages", walk());
    store.opened();
    const Switching refused = store.turn(word, enabled);
    REQUIRE_FALSE(refused.has_value());
    CHECK(told<EntryWordRefusal>(refused.error()) == EntryWordRefusal{});
    CHECK(store.callsOfTheAct().empty());
}

TEST_CASE("a removal that is not finished cannot be switched", "[addons][store]") {
    const bool enabled = GENERATE(kOn, kOff);
    SwitchingStore store;
    store.builder().tombstone(maze()).switchedOn(walk());
    store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, kTriesToTheEnd);
    REQUIRE(wordsOf(store.opened().index()) ==
            Names{"maze.0 installed removing", "walk.0 installed on"});
    const Switching refused = store.turn(maze(), enabled);
    REQUIRE_FALSE(refused.has_value());
    CHECK(told<EntryWordRefusal>(refused.error()).code == AddonCode::StoreUnknownPackage);
    CHECK(store.callsOfTheAct().empty());
}

TEST_CASE("a version that is switched on takes the place of the other in one publish",
          "[addons][store]") {
    const bool isLaterFirst = GENERATE(false, true);
    CAPTURE(isLaterFirst);
    SwitchingStore store;
    if (isLaterFirst) {
        store.builder().received(laterWalk());
    }
    store.builder().switchedOn(lamp()).entry(entryOf(walk(), settle)).package("packages", walk());
    if (!isLaterFirst) {
        store.builder().received(laterWalk());
    }
    StoreIndexMemento expected = store.opened().index();
    for (StoreEntry& entry : expected.entries) {
        entry.enabled = entry.id != idOf(walk());
    }
    const Switching done = store.turn(laterWalk(), kOn);
    REQUIRE(done.has_value());
    CHECK(done->id == idOf(laterWalk()));
    CHECK(done->changed);
    CHECK(done->switchedOff == idOf(walk()));
    CHECK(store.list() == expected);
    CHECK(store.opened().index() == expected);
    CHECK(store.replacements() == Names{"index.json.previous", "index.json"});
    CHECK_FALSE(std::ranges::contains(store.wordsOfTheEarlierList(), "walk.0 installed on"));

    const Names rebuilt = store.wordsAfterTheListIsLost();
    CHECK(std::ranges::contains(rebuilt, "walk.0 installed"));
    CHECK(std::ranges::contains(rebuilt, "lamp.0 installed on"));
}

TEST_CASE("an add-on that is switched off does not come back on when the list is lost",
          "[addons][store]") {
    SwitchingStore store;
    store.builder().entry(entryOf(walk(), settle)).package("packages", walk()).switchedOn(lamp());
    StoreIndexMemento expected = store.opened().index();
    expected.entries.front().enabled = false;
    REQUIRE(store.wordsOfTheEarlierList() == Names{"walk.0 installed on", "lamp.0 installed on"});

    const Switching done = store.turn(walk(), kOff);
    REQUIRE(done.has_value());
    CHECK(*done == changed(walk()));
    CHECK(store.list() == expected);
    CHECK(store.opened().index() == expected);
    CHECK(store.replacements() == Names{"index.json.previous", "index.json"});
    CHECK(store.wordsOfTheEarlierList() == Names{"walk.0 installed", "lamp.0 installed on"});
    CHECK(store.wordsAfterTheListIsLost() == Names{"walk.0 installed", "lamp.0 installed on"});
}

TEST_CASE("an add-on is switched off whatever became of its file, which is not looked at",
          "[addons][store]") {
    SwitchingStore store;
    SECTION("the file is damaged") {
        store.builder()
            .entry(entryOf(walk(), switchOn))
            .package("packages", withOtherBytes(walk()));
    }
    SECTION("the folder is lost") {
        store.builder().entry(entryOf(walk(), switchOn)).withoutFolder("packages");
    }
    SECTION("it has a problem") {
        store.builder()
            .entry(entryOf(walk(),
                           [](SampleEntry& entry) {
                               switchOn(entry);
                               leaveAProblem(entry);
                           }))
            .package("packages", walk());
    }
    StoreIndexMemento expected = store.opened().index();
    expected.entries.front().enabled = false;
    CHECK(store.turn(walk(), kOff).has_value());
    CHECK(store.list() == expected);
    CHECK_FALSE(store.hasTouchedAPackage());
    CHECK(store.judge().depths.empty());
}

TEST_CASE("a package that is not proven stays off and nothing changes", "[addons][store]") {
    SwitchingStore store;
    store.builder().switchedOn(walk());
    const SamplePackage& package = laterWalk();
    PackageRefusal expected;
    SECTION("one byte is another one") {
        store.builder().entry(entryOf(package)).package("packages", withOtherBytes(package));
        expected.code = AddonCode::PackageCorrupt;
    }
    SECTION("the folder is lost") {
        store.builder().entry(entryOf(package, receive)).withoutFolder("received");
        expected.code = AddonCode::PackageMissing;
    }
    SECTION("the file is not on this device") {
        store.builder().installed(package);
        store.disk().answerLook(in("packages", package), lookWith(FilePresence::NotLocal));
        expected.code = AddonCode::PackageNotLocal;
    }
    SECTION("another program holds the file") {
        store.builder().installed(package);
        store.disk().refuseWhile({.kind = StoreCallKind::Open, .name = in("packages", package)},
                                 kDenied, [] { return true; });
        expected = {.code = AddonCode::PackageUnreadable,
                    .values = {RefusalValue::ofInteger(kDenied.number)}};
    }
    SECTION("this game refuses it") {
        store.builder().installed(package);
        expected = {.code = AddonCode::ApiDraft,
                    .values = {RefusalValue::ofInteger(1), RefusalValue::ofInteger(1),
                               RefusalValue::ofInteger(2)}};
        store.judge().judge = [&](PackageSource&, IntakeDepth, const PackageId&) {
            return JudgedPackage{.result = {.accepted = std::nullopt, .refusal = expected}};
        };
    }
    CHECK(told<PackageRefusal>(store.refusalThatChangesNothing(package, kOn)) == expected);
    CHECK(store.table().asked().empty());
}

TEST_CASE("a problem of an earlier day neither forbids the switch nor outlives the proof",
          "[addons][store]") {
    const bool isRepaired = GENERATE(true, false);
    CAPTURE(isRepaired);
    SwitchingStore store;
    store.builder()
        .entry(entryOf(walk(), leaveAProblem))
        .package("packages", isRepaired ? walk() : withOtherBytes(walk()));
    REQUIRE(wordsOf(store.opened().index()) == Names{"walk.0 installed package.corrupt"});
    if (isRepaired) {
        CHECK(store.turn(walk(), kOn).has_value());
        CHECK(store.words() == Names{"walk.0 installed on"});
    } else {
        CHECK(told<PackageRefusal>(store.refusalThatChangesNothing(walk(), kOn)).code ==
              AddonCode::PackageCorrupt);
    }
}

TEST_CASE("the proof renews what the list says about the package", "[addons][store]") {
    SwitchingStore store;
    std::string stale = textOf({entryOf(walk())});
    for (const auto& [now, then] :
         {std::pair<std::string_view, std::string_view>{R"("intake": 1)", R"("intake": 0)"},
          std::pair<std::string_view, std::string_view>{R"("Lantern Room")", R"("Other")"}}) {
        REQUIRE(stale.contains(now));
        stale.replace(stale.find(now), now.size(), then);
    }
    store.builder().file(kIndex, stale).package("packages", walk());
    REQUIRE(store.opened().index() == readingOf(stale).index);
    CHECK(store.turn(walk(), kOn).has_value());
    CHECK(store.list() == readingOf(textOf({entryOf(walk(), switchOn)})).index);
}

TEST_CASE("a list that no game could read back is not published", "[addons][store]") {
    SwitchingStore store;
    store.builder().installed(walk());
    const PackageJudge judge = store.judge().judge;
    store.judge().judge = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
        JudgedPackage judged = judge(source, depth, id);
        judged.labels.value().title.clear();
        return judged;
    };
    CHECK(told<PublishRefusal>(store.refusalThatChangesNothing(walk(), kOn)).code ==
          AddonCode::StoreUnpublishable);
}

TEST_CASE("two add-ons that clash are not on together, and the earlier in the list is told first",
          "[addons][store]") {
    const bool isEarlierOn = GENERATE(true, false);
    CAPTURE(isEarlierOn);
    SwitchingStore store;
    store.builder()
        .entry(entryOf(lamp(), [&](SampleEntry& entry) { entry.enabled = isEarlierOn; }))
        .package("packages", lamp())
        .entry(entryOf(walk(), [&](SampleEntry& entry) { entry.enabled = !isEarlierOn; }))
        .package("packages", walk());
    store.table().clash(lamp(), walk());
    CHECK(
        told<EnableConflict>(store.refusalThatChangesNothing(isEarlierOn ? walk() : lamp(), kOn)) ==
        ClashTableStrategy::between(idOf(lamp()), idOf(walk())));
}

TEST_CASE("a package is compared with the shared ones that stay on, in the order of the list",
          "[addons][store]") {
    const SamplePackage door = SamplePackage::of("door");
    const SamplePackage gate = SamplePackage::of("gate");
    SwitchingStore store;
    store.table().clash(walk(), laterWalk()).clash(cave(), laterWalk()).clash(door, laterWalk());
    std::string text =
        textOf({entryOf(lamp(), switchOn), entryOf(cave()), entryOf(walk(), switchOn),
                entryOf(laterWalk()), entryOf(door, switchOn), entryOf(gate, switchOn)});
    std::vector<Pair> expected{{"lamp", "walk"}, {"walk", "door"}};
    const bool isDoorShared = GENERATE(true, false);
    CAPTURE(isDoorShared);
    if (!isDoorShared) {
        const std::string_view shared = R"("shared")";
        text.replace(text.find(shared, text.find(door.id)), shared.size(), R"("local")");
        expected = {{"lamp", "walk"}, {"walk", "gate"}};
    }
    store.builder().file(kIndex, text);
    for (const SamplePackage& package : {lamp(), cave(), walk(), laterWalk(), door, gate}) {
        store.builder().package("packages", package);
    }
    if (isDoorShared) {
        CHECK(told<EnableConflict>(store.refusalThatChangesNothing(laterWalk(), kOn)) ==
              ClashTableStrategy::between(idOf(laterWalk()), idOf(door)));
    } else {
        CHECK(store.turn(laterWalk(), kOn).has_value());
    }
    CHECK(store.table().asked() == expected);
}

TEST_CASE("a package for this player alone clashes with nothing", "[addons][store]") {
    SwitchingStore store;
    store.builder().switchedOn(lamp()).installed(walk());
    store.table().clash(lamp(), walk());
    const PackageJudge judge = store.judge().judge;
    store.judge().judge = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
        JudgedPackage judged = judge(source, depth, id);
        judged.labels.value().packageClass = PackageClass::Local;
        return judged;
    };
    CHECK(store.turn(walk(), kOn).has_value());
    CHECK(store.table().asked().empty());
}

TEST_CASE("two rooms that set one rule differently are not on together", "[addons][store]") {
    const SamplePackage quiet = quietRoom();
    SwitchingStore store;
    store.builder().switchedOn(lamp()).installed(quiet).installed(walk());
    const game::RoomPresetClashStrategy presets;
    const PackageSwitchCommand command(store.opened(), presets);
    const Switching refused = command.execute({.package = quiet.id, .enabled = true});
    REQUIRE_FALSE(refused.has_value());
    CHECK(told<EnableConflict>(refused.error()) == EnableConflict{.kind = "room-preset",
                                                                  .thing = "auto-aim",
                                                                  .first = idOf(lamp()),
                                                                  .second = idOf(quiet)});
    CHECK(command.execute({.package = walk().id, .enabled = true}).has_value());
    CHECK(store.words() ==
          Names{"lamp.0 installed on", "quiet.0 installed", "walk.0 installed on"});
}

TEST_CASE("a switch whose list cannot be written changes nothing", "[addons][store]") {
    const bool enabled = GENERATE(kOn, kOff);
    CAPTURE(enabled);
    SwitchingStore store;
    store.builder()
        .entry(entryOf(walk(), [&](SampleEntry& entry) { entry.enabled = !enabled; }))
        .package("packages", walk())
        .installed(lamp());
    store.opened();
    PublishRefusal expected;
    SECTION("the drive is full") {
        store.disk().refuse({.kind = StoreCallKind::Create, .name = "index.json.new"}, kFull);
        expected = {.step = PublishStep::CreatePending, .refusal = kFull};
    }
    SECTION("the lock is another one") {
        store.disk().refuseWhile({.kind = StoreCallKind::CompareLock}, kFull, [] { return true; });
        expected = {.code = AddonCode::StoreLockMoved, .step = PublishStep::CompareLock};
    }
    const Names before = store.words();
    const StoreIndexMemento index = store.opened().index();
    const Switching refused = store.turn(walk(), enabled);
    REQUIRE_FALSE(refused.has_value());
    CHECK(told<PublishRefusal>(refused.error()) == expected);
    CHECK(store.words() == before);
    CHECK(store.opened().index() == index);
}

TEST_CASE("the list stays as it is when the earlier one would give an add-on back",
          "[addons][store]") {
    const bool isSwap = GENERATE(true, false);
    CAPTURE(isSwap);
    SwitchingStore store;
    store.builder().switchedOn(walk()).installed(laterWalk());
    store.opened();
    store.disk().refuseWhile({.kind = StoreCallKind::List, .name = "."}, kDenied,
                             [] { return true; });
    CHECK(told<PublishRefusal>(
              store.refusalThatChangesNothing(isSwap ? laterWalk() : walk(), isSwap)) ==
          PublishRefusal{.step = PublishStep::ListRoot, .refusal = kDenied});
    CHECK(store.replacements().empty());
}
