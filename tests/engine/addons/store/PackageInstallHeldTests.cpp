#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageInstallCommand.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "LogCapture.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;

namespace {

using Installation = Expected<InstalledPackage, PackageInstallRefusal>;

const std::string kCorrupt = "package.corrupt";
constexpr usize kMostEntries = 256;

std::string textOf(const SamplePackage& package) {
    return {package.bytes.begin(), package.bytes.end()};
}

PackageId idOf(const SamplePackage& package) {
    return {.bytes = test::PlainIdentityBuilder(package.bytes).build().id};
}

PackageInstallRefusal ofTheStore(AddonCode code, std::optional<SystemRefusal> refusal = {}) {
    PackageRefusal reason{.code = code};
    if (refusal) {
        reason.values.front() = RefusalValue::ofInteger(refusal->number);
    }
    return {.reason = std::move(reason)};
}

SamplePackage walkWithAPace() {
    test::HostilePackageBuilder builder;
    builder.part("addon.json",
                 R"({"format":1,"id":"walk","version":[1,0,9],"api":1,"draft":1,)"
                 R"("title":"Lantern Room","uses":[],"provides":[{"kind":"room-preset",)"
                 R"("name":"rules","auto-aim":true}],"settings":[{"name":"pace","scope":"room",)"
                 R"("type":"integer","min":0,"max":9,"default":1}]})");
    SamplePackage package{.addon = "walk", .version = 9, .bytes = builder.build().bytes, .id = {}};
    package.id = test::PlainIdentityBuilder::hexText(idOf(package).bytes);
    return package;
}

Edit asReceived(bool enabled) {
    return [enabled](SampleEntry& entry) {
        settle(entry);
        receive(entry);
        entry.enabled = enabled;
        entry.adopted = true;
    };
}

Edit asInstalledWith(std::string problem) {
    return [problem = std::move(problem)](SampleEntry& entry) {
        settle(entry);
        entry.problem = problem;
    };
}

class HoldingStore : public test::opened::OpenedStoreFixture {
public:
    HoldingStore() : OpenedStoreFixture("package-install-held") {}

    HoldingStore& between(const SampleEntry& entry) {
        builder()
            .entry(entryOf(walk(), settle))
            .package("packages", walk())
            .entry(entry)
            .entry(entryOf(lamp(), receive))
            .package("received", lamp());
        return *this;
    }

    void lay() {
        if (!has(kIndex)) {
            builder().build();
        }
    }

    HoldingStore& settled() {
        lay();
        REQUIRE(open().store != nullptr);
        REQUIRE(open().store != nullptr);
        REQUIRE(opensUnchanged());
        return *this;
    }

    Installation install(const SamplePackage& package) {
        lay();
        scratch().file("arriving.gwad", ::textOf(package));
        m_callsBefore = disk().calls().size();
        return PackageInstallCommand(means(), test::opened::installationBeside(root()))
            .execute({.source = root().parent_path() / "arriving.gwad", .store = root()});
    }

    Names changes() {
        Names made;
        for (usize number = m_callsBefore; number < disk().calls().size(); ++number) {
            const StoreCall& call = disk().calls().at(number);
            if (call.result == test::StoreCallResult::Refused) {
                continue;
            }
            const std::string from = call.name.parent_path().generic_string();
            const std::string to = call.target ? call.target->parent_path().generic_string() : "";
            if (call.kind == StoreCallKind::Replace &&
                call.target == std::filesystem::path(kIndex)) {
                made.emplace_back("list");
            } else if (call.kind == StoreCallKind::Replace && to == "packages") {
                made.push_back(from + " over packages");
            } else if (call.kind == StoreCallKind::MoveToFreeName) {
                made.push_back(std::format("{} to {}", from, to));
            } else if (call.kind == StoreCallKind::Remove && !from.empty()) {
                made.push_back("delete in " + from);
            }
        }
        return made;
    }

    StoreEntry entryOfCave() const {
        const StoreIndexMemento index = list();
        const auto cave =
            std::ranges::find(index.entries, idOf(test::recovered::cave()), &StoreEntry::id);
        REQUIRE(cave != index.entries.end());
        return *cave;
    }

    bool isInPlace(const SamplePackage& package) const {
        return has(in("packages", package)) && text(in("packages", package)) == ::textOf(package) &&
               !has(in("received", package)) && std::filesystem::is_empty(root() / "incoming");
    }

    PackageInstallRefusal refusalThatChangesNothing(const SamplePackage& package) {
        const FolderSnapshot before = picture();
        const Installation refused = install(package);
        CHECK(picture() == before);
        REQUIRE_FALSE(refused.has_value());
        return refused.error();
    }

    void onceAt(test::ChosenCall call, const std::function<void()>& change) {
        disk().refuseWhile(std::move(call), kFull, [change] {
            change();
            return false;
        });
    }

private:
    usize m_callsBefore = 0;
};

} // namespace

TEST_CASE("a received package that the player installs becomes the player's own",
          "[addons][store]") {
    const bool isOn = GENERATE(true, false);
    CAPTURE(isOn);
    HoldingStore store;
    store.between(entryOf(cave(), asReceived(isOn))).builder().package("received", cave());
    store.settled();
    const StoreIndexMemento before = store.list();
    const Installation done = store.install(cave());
    REQUIRE(done.has_value());
    CHECK(done->changed);
    CHECK(done->id == idOf(cave()));
    CHECK_FALSE(done->note.has_value());
    CHECK(done->noteOnTheSource == Finding{.code = AddonCode::StoreNowTrusted});
    CHECK(store.changes() == Names{"list", "received to packages", "delete in incoming"});
    CHECK(store.isInPlace(cave()));
    StoreIndexMemento expected = before;
    StoreEntry& trusted = expected.entries.at(1);
    trusted.state = StoredState::Installed;
    trusted.adopted = false;
    trusted.addedDay = kToday;
    CHECK(store.list() == expected);
    CHECK(trusted.enabled == isOn);
    CHECK(trusted.settings.size() == 1);
    CHECK(trusted.usedDay < trusted.addedDay);
    store.settled();
    CHECK(store.list() == expected);
}

TEST_CASE("a package that is installed and whole changes nothing", "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), settle)).builder().package("packages", cave());
    store.settled();
    const FolderSnapshot before = store.picture();
    const Installation done = store.install(cave());
    REQUIRE(done.has_value());
    CHECK(*done == InstalledPackage{.id = idOf(cave())});
    CHECK(store.changes() == Names{"delete in incoming"});
    CHECK(store.picture() == before);
}

TEST_CASE("a mark that a whole file no longer deserves leaves the entry, and the file stays",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), asInstalledWith(kCorrupt))).builder().package("packages", cave());
    store.settled();
    StoreIndexMemento expected = store.list();
    expected.entries.at(1).problem.clear();
    const Installation done = store.install(cave());
    REQUIRE(done.has_value());
    CHECK(*done == InstalledPackage{.id = idOf(cave()), .changed = true});
    CHECK(store.changes() == Names{"list", "delete in incoming"});
    CHECK(store.list() == expected);
    CHECK(store.isInPlace(cave()));
}

TEST_CASE("an installed package without a sound file is repaired from the source, the file first",
          "[addons][store]") {
    HoldingStore store;
    std::string problem = kCorrupt;
    std::string placed = "incoming over packages";
    SECTION("other bytes that nobody has noticed yet") {
        problem.clear();
        store.builder().package("packages", withOtherBytes(cave()));
    }
    SECTION("other bytes") {
        store.builder().package("packages", withOtherBytes(cave()));
    }
    SECTION("too few bytes") {
        store.builder().file(in("packages", cave()), "half");
    }
    SECTION("no file") {
        problem = "package.missing";
        placed = "incoming to packages";
    }
    SECTION("a file that is not on this machine") {
        problem = "package.not-local";
        store.builder().package("packages", cave());
        store.disk().answerLook(in("packages", cave()), lookWith(FilePresence::NotLocal));
    }
    CAPTURE(problem);
    store.between(entryOf(cave(), asInstalledWith(problem))).settled();
    StoreIndexMemento expected = store.list();
    expected.entries.at(1).problem.clear();
    const Installation done = store.install(cave());
    REQUIRE(done.has_value());
    CHECK(*done == InstalledPackage{.id = idOf(cave()), .changed = true});
    CHECK(store.changes() == Names{placed, "list"});
    CHECK(store.list() == expected);
    CHECK(store.isInPlace(cave()));
}

TEST_CASE("a file that cannot be read is replaced, since the arriving one was read whole",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), settle)).builder().package("packages", cave());
    store.settled();
    store.disk().refuse({.kind = StoreCallKind::Read, .name = in("packages", cave())}, kFull,
                        kTriesToTheEnd);
    const Installation done = store.install(cave());
    REQUIRE(done.has_value());
    CHECK(done->changed);
    CHECK(store.changes() == Names{"incoming over packages", "list"});
    CHECK(store.words().at(1) == "cave.0 installed on");
}

TEST_CASE("a length in the list that is not the package's is put right", "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), [](SampleEntry& entry) { ++entry.bytes; }))
        .builder()
        .package("packages", cave());
    store.settled();
    CHECK(store.install(cave()).has_value());
    CHECK(store.entryOfCave().fileBytes == cave().bytes.size());
    const Installation again = store.install(cave());
    REQUIRE(again.has_value());
    CHECK_FALSE(again->changed);
}

TEST_CASE("a received package without a sound file is installed from the source",
          "[addons][store]") {
    HoldingStore store;
    Names expected{"incoming to packages", "list"};
    std::string problem = kCorrupt;
    SECTION("other bytes") {
        store.builder().package("received", withOtherBytes(cave()));
        expected.emplace_back("delete in received");
    }
    SECTION("no file") {
        problem = "package.missing";
    }
    SECTION("other bytes, and what a stopped install left") {
        store.builder().package("received", withOtherBytes(cave())).package("packages", cave());
        expected = {"incoming over packages", "list", "delete in received"};
    }
    CAPTURE(problem);
    store
        .between(entryOf(cave(),
                         [&](SampleEntry& entry) {
                             asReceived(true)(entry);
                             entry.problem = problem;
                         }))
        .settled();
    const StoreEntry before = store.entryOfCave();
    const Installation done = store.install(cave());
    REQUIRE(done.has_value());
    CHECK(done->changed);
    CHECK(done->noteOnTheSource.has_value());
    CHECK(store.changes() == expected);
    CHECK(store.isInPlace(cave()));
    CHECK(store.words() == Names{"walk.0 installed on", "cave.0 installed on", "lamp.0 received"});
    CHECK(store.entryOfCave().settings == before.settings);
    CHECK(store.entryOfCave().carried == before.carried);
    CHECK(store.entryOfCave().addedDay == kToday);
    CHECK(store.settled().words().at(1) == "cave.0 installed on");
}

TEST_CASE("a received package takes the place of a file under its name in the other folder",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), asReceived(true)))
        .builder()
        .package("received", cave())
        .package("packages", withOtherBytes(cave()));
    store.settled();
    REQUIRE(store.install(cave()).has_value());
    CHECK(store.changes() == Names{"list", "received over packages", "delete in incoming"});
    CHECK(store.isInPlace(cave()));
    CHECK(store.words().at(1) == "cave.0 installed on");
}

TEST_CASE("a former received file that cannot go yet does not undo the install",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), asReceived(true)))
        .builder()
        .package("received", withOtherBytes(cave()));
    store.settled();
    SECTION("the system refuses, and the next opening deletes it") {
        store.disk().refuse({.kind = StoreCallKind::Remove, .name = in("received", cave())},
                            kDenied, kTriesToTheEnd);
        std::optional<Installation> done;
        const std::vector<std::string> warnings =
            test::warningsWhile([&] { done = store.install(cave()); });
        REQUIRE(done.has_value());
        CHECK(done->has_value());
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().contains(cave().fileName()));
        CHECK(store.has(in("received", cave())));
        store.settled();
        CHECK(store.isInPlace(cave()));
    }
    SECTION("another program holds it for a moment") {
        store.disk().refuse({.kind = StoreCallKind::Remove, .name = in("received", cave())},
                            kDenied, 3);
        CHECK(store.install(cave()).has_value());
        CHECK(store.isInPlace(cave()));
    }
    SECTION("the new file is not there any more") {
        store.onceAt({.kind = StoreCallKind::Replace, .name = "index.json.new"}, [&] {
            std::filesystem::rename(store.root() / in("packages", cave()),
                                    store.root().parent_path() / "taken.gwad");
        });
        CHECK(store.install(cave()).has_value());
        CHECK(store.has(in("received", cave())));
    }
    SECTION("the new file has another length") {
        store.onceAt({.kind = StoreCallKind::Replace, .name = "index.json.new"},
                     [&] { store.scratch().file("store/" + in("packages", cave()), "other"); });
        CHECK(store.install(cave()).has_value());
        CHECK(store.has(in("received", cave())));
    }
    SECTION("the lock was exchanged") {
        store.disk().refuse({.kind = StoreCallKind::CompareLock, .nth = 5}, kDenied);
        CHECK(store.install(cave()).has_value());
        CHECK(store.has(in("received", cave())));
    }
    CHECK(store.words().at(1) == "cave.0 installed on");
}

TEST_CASE("only a file in the folder of received add-ons is deleted after the install",
          "[addons][store]") {
    HoldingStore store;
    const std::string name = "store/" + in("received", cave());
    store.between(entryOf(cave(), asReceived(true)));
    store.scratch().folder("elsewhere");
    store.lay();
    SECTION("a folder") {
        store.scratch().folder(name);
    }
    SECTION("a link") {
        REQUIRE(store.scratch().linkedFolder(name, store.root().parent_path() / "elsewhere"));
    }
    store.settled();
    CHECK(store.install(cave()).has_value());
    CHECK(store.changes() == Names{"incoming to packages", "list"});
    CHECK(store.has(in("received", cave())));
    CHECK(store.has(in("packages", cave())));
    CHECK(store.words().at(1) == "cave.0 installed on");
}

TEST_CASE("what is not the store's own file at the name stays and refuses the repair",
          "[addons][store]") {
    const std::string state = GENERATE("installed", "received");
    CAPTURE(state);
    HoldingStore store;
    const std::string name = "store/" + in("packages", cave());
    if (state == "received") {
        store.builder().package("received", cave());
    }
    store.between(entryOf(cave(), [&](SampleEntry& entry) {
        settle(entry);
        entry.state = state;
        entry.problem = state == "installed" ? "package.missing" : "";
    }));
    store.scratch().folder("elsewhere");
#ifdef _WIN32
    SECTION("a file whose name differs in the case of its letters") {
        if (state == "received") {
            return;
        }
        std::string other = cave().fileName();
        other.front() = 'C';
        store.builder().file("packages/" + other, "mine");
    }
#endif
    store.lay();
    SECTION("a folder") {
        store.scratch().folder(name);
    }
    SECTION("a link") {
        REQUIRE(store.scratch().linkedFolder(name, store.root().parent_path() / "elsewhere"));
    }
    store.settled();
    CHECK(store.refusalThatChangesNothing(cave()) == ofTheStore(AddonCode::StoreNameTaken));
}

TEST_CASE("a place that cannot be looked at refuses the repair with the system's number",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), asInstalledWith(kCorrupt)))
        .builder()
        .package("packages", withOtherBytes(cave()));
    store.settled();
    SECTION("the file") {
        store.disk().answerLook(
            in("packages", cave()),
            {.presence = FilePresence::Unreadable, .length = 0, .refusal = kFull});
    }
    SECTION("the folder") {
        store.disk().refuse({.kind = StoreCallKind::List, .name = "packages", .nth = 3}, kFull);
    }
    CHECK(store.refusalThatChangesNothing(cave()) == ofTheStore(AddonCode::StoreUnwritable, kFull));
}

TEST_CASE("a received file that cannot be moved stays received, with the mark that it had",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), asReceived(true))).builder().package("received", cave());
    store.settled();
    const test::ChosenCall move{.kind = StoreCallKind::MoveToFreeName};
    SECTION("another program holds it") {
        store.disk().refuse(move, kDenied, kTriesToTheEnd);
        CHECK(store.refusalThatChangesNothing(cave()) ==
              ofTheStore(AddonCode::StoreUnwritable, kDenied));
    }
    SECTION("the name was taken meanwhile") {
        store.onceAt(move,
                     [&] { store.scratch().file("store/" + in("packages", cave()), "mine"); });
        const Installation refused = store.install(cave());
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.error() == ofTheStore(AddonCode::StoreNameTaken));
        CHECK(store.text(in("packages", cave())) == "mine");
    }
    CHECK(store.words().at(1) == "cave.0 received on adopted");
}

TEST_CASE("an install that ends between the list and the move leaves the package received and off",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), asReceived(true))).builder().package("received", cave());
    store.settled();
    store.disk().refuseWhile({.kind = StoreCallKind::MoveToFreeName}, kFull, [&] {
        store.disk().refuse({.kind = StoreCallKind::Create}, kDenied, kTriesToTheEnd);
        return true;
    });
    std::optional<Installation> refused;
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { refused = store.install(cave()); });
    REQUIRE(refused.has_value());
    REQUIRE_FALSE(refused->has_value());
    CHECK(refused->error() == ofTheStore(AddonCode::StoreUnwritable, kFull));
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().contains("next opening"));
    CHECK(store.words().at(1) == "cave.0 installed on");
    const StoreEntry halfway = store.entryOfCave();
    store.settled();
    CHECK(store.words().at(1) == "cave.0 received");
    CHECK(store.entryOfCave().settings == halfway.settings);
    CHECK(store.text(in("received", cave())) == ::textOf(cave()));
    CHECK_FALSE(store.has(in("packages", cave())));
}

TEST_CASE("a repair whose list cannot be written keeps the mark, and the next install clears it",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), asInstalledWith(kCorrupt)))
        .builder()
        .package("packages", withOtherBytes(cave()));
    store.settled();
    const StoreIndexMemento before = store.list();
    store.disk().refuse({.kind = StoreCallKind::Create, .name = "index.json.new"}, kFull);
    const Installation refused = store.install(cave());
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == ofTheStore(AddonCode::StoreUnwritable, kFull));
    CHECK(store.list() == before);
    CHECK(store.isInPlace(cave()));
    REQUIRE(store.install(cave()).has_value());
    CHECK(store.words().at(1) == "cave.0 installed on");
}

TEST_CASE("a received version takes over what it has no value for, and a repaired one nothing",
          "[addons][store]") {
    const SamplePackage newer = walkWithAPace();
    const std::string state = GENERATE("installed", "received");
    const std::string own = GENERATE("", "5");
    CAPTURE(state, own);
    HoldingStore store;
    store.builder()
        .entry(entryOf(walk(), settle))
        .package("packages", walk())
        .entry(entryOf(newer, [&](SampleEntry& entry) {
            entry.state = state;
            if (!own.empty()) {
                entry.settings = {{.name = "pace", .json = own}};
            }
        }));
    store.builder().package(state == "installed" ? "packages" : "received",
                            state == "installed" ? withOtherBytes(newer) : newer);
    store.settled();
    REQUIRE(store.install(newer).has_value());
    const std::vector<StoredSetting> settings = store.list().entries.back().settings;
    if (!own.empty()) {
        CHECK(settings == std::vector<StoredSetting>{{.name = "pace", .value = 5}});
    } else if (state == "received") {
        CHECK(settings == std::vector<StoredSetting>{{.name = "pace", .value = 3}});
    } else {
        CHECK(settings.empty());
    }
}

TEST_CASE("an entry that names another add-on than its package is not installed over",
          "[addons][store]") {
    HoldingStore store;
    SampleEntry wrong = entryOf(cave());
    wrong.addon = "cavern";
    SamplePackage misnamed = cave();
    misnamed.addon = "cavern";
    store.between(wrong).builder().package("packages", misnamed);
    store.settled();
    CHECK(store.refusalThatChangesNothing(cave()) == ofTheStore(AddonCode::PackageCorrupt));
}

TEST_CASE("a full list still takes a package that it holds", "[addons][store]") {
    HoldingStore store;
    store.builder().withoutFolder("packages").entry(entryOf(cave(), asReceived(false)));
    for (usize number = 1; number < kMostEntries; ++number) {
        store.builder().entry(entryOf(SamplePackage::of(std::format("sample-{}", number))));
    }
    store.builder().package("received", cave());
    CHECK(store.install(cave()).has_value());
    CHECK(store.words().front() == "cave.0 installed");
    CHECK(store.list().entries.size() == kMostEntries);
}

TEST_CASE("a file that a removal could not delete serves the new install or gives way to it",
          "[addons][store]") {
    HoldingStore store;
    std::string state = "installed";
    Names expected;
    SECTION("its bytes are those of the package") {
        store.builder().package("packages", cave());
        expected = {"list", "delete in incoming"};
    }
    SECTION("it has other bytes") {
        store.builder().package("packages", withOtherBytes(cave()));
        expected = {"incoming over packages", "list"};
    }
    SECTION("it lies with the received ones") {
        state = "received";
        store.builder().package("received", cave());
        expected = {"incoming to packages", "list", "delete in received"};
    }
    SECTION("it lies in both folders") {
        store.builder().package("packages", cave()).package("received", cave());
        expected = {"list", "delete in received", "delete in incoming"};
    }
    CAPTURE(state);
    store.between(entryOf(cave(), [&](SampleEntry& entry) {
        entry.settings = {{.name = "pace", .json = "3"}};
        entry.state = state;
        markRemoved(entry);
    }));
    for (const std::string folder : {"packages", "received"}) {
        store.disk().refuse({.kind = StoreCallKind::Remove, .name = in(folder, cave())}, kDenied,
                            kTriesToTheEnd);
    }
    const Installation done = store.install(cave());
    REQUIRE(done.has_value());
    CHECK(*done == InstalledPackage{.id = idOf(cave()), .changed = true});
    CHECK(store.changes() == expected);
    CHECK(store.isInPlace(cave()));
    CHECK(store.words() == Names{"walk.0 installed on", "lamp.0 received", "cave.0 installed"});
    CHECK(store.entryOfCave().settings.empty());
    store.settled();
    CHECK(store.isInPlace(cave()));
}

TEST_CASE("a held file of a removal refuses the new install, and the removal stands",
          "[addons][store]") {
    HoldingStore store;
    store.between(entryOf(cave(), markRemoved))
        .builder()
        .package("packages", withOtherBytes(cave()));
    store.disk().refuse({.kind = StoreCallKind::Remove, .name = in("packages", cave())}, kDenied,
                        kTriesToTheEnd);
    SECTION("the file cannot be replaced either") {
        store.disk().refuse({.kind = StoreCallKind::Replace, .nth = 2}, kDenied, kTriesToTheEnd);
    }
    SECTION("the file is replaced, and the list cannot be written") {
        store.disk().refuse({.kind = StoreCallKind::Create, .name = "index.json.new"}, kDenied,
                            kTriesToTheEnd);
    }
    const Installation refused = store.install(cave());
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == ofTheStore(AddonCode::StoreUnwritable, kDenied));
    CHECK(store.words().at(1) == "cave.0 installed removing");
    store.settled();
    CHECK(store.words() == Names{"walk.0 installed on", "lamp.0 received"});
    CHECK_FALSE(store.has(in("packages", cave())));
}
