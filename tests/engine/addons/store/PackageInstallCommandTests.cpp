#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageInstallCommand.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/SystemRefusal.h"

#include "LogCapture.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::FolderSnapshotBuilder;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;

namespace {

using Installation = Expected<InstalledPackage, PackageInstallRefusal>;
using Number = std::optional<u64>;

constexpr u64 kSpare = 67'108'864;
constexpr usize kMostEntries = 256;
#ifdef _WIN32
constexpr SystemRefusal kExists{.number = 183};
#else
constexpr SystemRefusal kExists{.number = EEXIST};
#endif

std::string textOf(const std::vector<u8>& bytes) {
    return {bytes.begin(), bytes.end()};
}

PackageId idOf(const std::vector<u8>& bytes) {
    return {.bytes = test::PlainIdentityBuilder(bytes).build().id};
}

PackageId idOf(const SamplePackage& package) {
    return idOf(package.bytes);
}

PackageRefusal reasonOf(AddonCode code, Number first = {}, Number second = {}, Number third = {}) {
    PackageRefusal reason{.code = code};
    usize place = 0;
    for (const Number number : {first, second, third}) {
        if (number) {
            reason.values.at(place) = RefusalValue::ofInteger(*number);
        }
        ++place;
    }
    return reason;
}

std::string listOfLength(usize length) {
    const auto listWith = [](usize filling) {
        return test::recovered::textOf({entryOf(walk(), [&](SampleEntry& entry) {
            entry.carried = {
                {.name = "later", .json = std::format("\"{}\"", std::string(filling, 'x'))}};
        })});
    };
    return listWith(length - listWith(0).size());
}

PackageInstallRefusal ofTheStore(PackageRefusal reason) {
    return {.reason = std::move(reason)};
}

PackageInstallRefusal ofTheSource(PackageRefusal reason) {
    return {.reason = std::move(reason), .isAboutTheSource = true};
}

SamplePackage walkWithAPace(std::string_view type) {
    test::HostilePackageBuilder builder;
    builder.part(
        "addon.json",
        std::format(R"({{"format":1,"id":"walk","version":[1,0,9],"api":1,"draft":1,)"
                    R"("title":"Lantern Room","uses":[],"provides":[{{"kind":"room-preset",)"
                    R"("name":"rules","auto-aim":true}}],"settings":[{{"name":"pace",)"
                    R"("scope":"room",{}}}]}})",
                    type));
    SamplePackage package{.addon = "walk", .version = 9, .bytes = builder.build().bytes, .id = {}};
    package.id = test::PlainIdentityBuilder::hexText(idOf(package).bytes);
    return package;
}

SampleEntry arrivedToday(SampleEntry& entry) {
    entry.added = kToday;
    entry.used = kToday;
    return entry;
}

class InstallingStore : public test::opened::OpenedStoreFixture {
public:
    InstallingStore() : OpenedStoreFixture("package-install") {}

    std::filesystem::path source() const { return home().parent_path() / "arriving.gwad"; }
    std::filesystem::path home() const { return test::opened::installationBeside(root()); }

    InstallingStore& arriving(const std::vector<u8>& bytes) {
        scratch().file("arriving.gwad", textOf(bytes));
        return *this;
    }
    InstallingStore& arriving(const SamplePackage& package) { return arriving(package.bytes); }

    Installation installFrom(const std::filesystem::path& path,
                             const std::optional<std::filesystem::path>& named) {
        return PackageInstallCommand(means(), home()).execute({.source = path, .store = named});
    }
    Installation install() { return installFrom(source(), root()); }

    void settleOnDisk() {
        if (!std::filesystem::exists(root())) {
            builder().build();
        }
        REQUIRE(open().store != nullptr);
        REQUIRE(open().store != nullptr);
        REQUIRE(opensUnchanged());
    }

    PackageInstallRefusal refusalThatChangesNothing() {
        const FolderSnapshot before = FolderSnapshotBuilder::build(home().parent_path());
        const Installation refused = install();
        CHECK(FolderSnapshotBuilder::build(home().parent_path()) == before);
        REQUIRE_FALSE(refused.has_value());
        return refused.error();
    }

    bool isNothingWaiting() const {
        return std::filesystem::is_empty(root() / "incoming") && !has("index.json.new");
    }

    std::filesystem::path waitingCopy() const {
        std::vector<std::filesystem::path> copies;
        std::ranges::copy(std::filesystem::directory_iterator(root() / "incoming"),
                          std::back_inserter(copies));
        REQUIRE(copies.size() == 1);
        return copies.front();
    }

    void onceAt(test::ChosenCall call, const std::function<void()>& change) {
        disk().refuseWhile(std::move(call), kFull, [this, change] {
            change();
            m_isMet = true;
            return false;
        });
    }
    bool wasMet() const { return m_isMet; }

private:
    bool m_isMet = false;
};

InstalledPackage installedAs(const SamplePackage& package) {
    return {.id = idOf(package), .changed = true};
}

} // namespace

TEST_CASE("a new package is installed whole, switched off and last in the list",
          "[addons][store]") {
    InstallingStore store;
    store.builder()
        .entry(entryOf(walk(), settle))
        .package("packages", walk())
        .received(lamp())
        .build();
    const Installation done = store.arriving(cave()).install();
    REQUIRE(done.has_value());
    CHECK(*done == installedAs(cave()));
    CHECK(store.list() ==
          readingOf(test::recovered::textOf(
                        {entryOf(walk(), settle), entryOf(lamp(), receive),
                         entryOf(cave(), [](SampleEntry& entry) { arrivedToday(entry); })}))
              .index);
    CHECK(store.text(in("packages", cave())) == textOf(cave().bytes));
    CHECK(readTextFile(store.source()) == textOf(cave().bytes));
    CHECK(store.text("notes.txt") == "mine");
    CHECK(store.isNothingWaiting());
    CHECK_FALSE(
        std::ranges::contains(store.disk().calls(), StoreCallKind::Remove, &StoreCall::kind));
    CHECK(store.isLockFree());
    CHECK(store.open().store != nullptr);
    CHECK(store.opensUnchanged());
    CHECK(store.words() == Names{"walk.0 installed on", "lamp.0 received", "cave.0 installed"});
}

TEST_CASE("the first install makes the store, with the lock before anything else in it",
          "[addons][store]") {
    const bool isNamed = GENERATE(true, false);
    CAPTURE(isNamed);
    InstallingStore store;
    store.arriving(cave());
    const std::filesystem::path root = isNamed ? store.root() : store.home() / "addons";
    REQUIRE_FALSE(std::filesystem::exists(root));
    const Installation done =
        store.installFrom(store.source(), isNamed ? std::optional(root) : std::nullopt);
    REQUIRE(done.has_value());
    CHECK(*done == installedAs(cave()));
    CHECK(readTextFile(root / in("packages", cave())) == textOf(cave().bytes));
    CHECK(wordsOf(readingOf(readTextFile(root / kIndex)).index) == Names{"cave.0 installed"});
    CHECK(std::filesystem::exists(root / "lock"));
    CHECK(std::filesystem::is_directory(root / "received"));
    CHECK(std::filesystem::is_directory(root / "incoming"));

    std::vector<StoreCallKind> changes;
    for (const StoreCall& call : store.disk().calls()) {
        if (changes.size() < 4 &&
            (call.kind == StoreCallKind::MakeFolder || call.kind == StoreCallKind::TakeLock ||
             call.kind == StoreCallKind::FlushFolder)) {
            changes.push_back(call.kind);
        }
    }
    CHECK(changes == std::vector{StoreCallKind::MakeFolder, StoreCallKind::FlushFolder,
                                 StoreCallKind::TakeLock, StoreCallKind::MakeFolder});
}

TEST_CASE("an install goes on in the empty folder that a stopped one left", "[addons][store]") {
    const bool hasLock = GENERATE(false, true);
    CAPTURE(hasLock);
    InstallingStore store;
    store.scratch().folder("store");
    if (hasLock) {
        store.scratch().file("store/lock");
    }
    const Installation done = store.arriving(cave()).install();
    REQUIRE(done.has_value());
    CHECK(store.words() == Names{"cave.0 installed"});
}

TEST_CASE("a store that cannot be made is told, and one made meanwhile is used",
          "[addons][store]") {
    InstallingStore store;
    store.arriving(cave());
    SECTION("the system refuses") {
        store.disk().refuse({.kind = StoreCallKind::MakeFolder}, kFull);
        CHECK(store.refusalThatChangesNothing() ==
              ofTheStore(reasonOf(AddonCode::StoreUnwritable, kFull.number)));
    }
    SECTION("more than one folder is missing") {
        const std::filesystem::path root = store.home().parent_path() / "not" / "yet";
        const Installation refused = store.installFrom(store.source(), root);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.error().reason.code == AddonCode::StoreUnwritable);
        CHECK_FALSE(std::filesystem::exists(root.parent_path()));
    }
    SECTION("another program makes it first") {
        store.onceAt({.kind = StoreCallKind::MakeFolder},
                     [&] { std::filesystem::create_directory(store.root()); });
        CHECK(store.install().has_value());
        CHECK(store.wasMet());
        CHECK(store.words() == Names{"cave.0 installed"});
    }
}

TEST_CASE("folders that cannot be flushed do not undo an install, and the log says so",
          "[addons][store]") {
    InstallingStore store;
    store.arriving(cave());
    store.disk().refuse({.kind = StoreCallKind::FlushFolder, .nth = 1}, kFull);
    store.disk().refuse({.kind = StoreCallKind::FlushFolder, .name = "packages"}, kFull);
    std::optional<Installation> done;
    const std::vector<std::string> warnings = test::warningsWhile([&] { done = store.install(); });
    REQUIRE(done.has_value());
    CHECK(done->has_value());
    REQUIRE(warnings.size() == 2);
    CHECK(warnings.front().contains("folder around"));
    CHECK(warnings.back().contains("installed add-on"));
}

TEST_CASE("another version arrives beside the installed one and takes its settings over",
          "[addons][store]") {
    const SamplePackage newer = walkWithAPace(R"("type":"integer","min":0,"max":9,"default":1)");
    InstallingStore store;
    store.builder().entry(entryOf(walk(), settle)).package("packages", walk()).build();
    REQUIRE(store.arriving(newer).install().has_value());
    CHECK(store.words() == Names{"walk.0 installed on", "walk.9 installed"});
    CHECK(store.has(in("packages", walk())));
    CHECK(store.has(in("packages", newer)));
    const StoreIndexMemento list = store.list();
    CHECK(list.entries.front().settings == list.entries.back().settings);
    CHECK(list.entries.back().settings == std::vector<StoredSetting>{{.name = "pace", .value = 3}});
}

TEST_CASE("the copy is installed, whatever becomes of the source after it", "[addons][store]") {
    InstallingStore store;
    store.builder().switchedOn(walk()).build();
    store.arriving(cave());
    store.onceAt({.kind = StoreCallKind::Flush}, [&] {
        std::filesystem::rename(store.source(), store.home() / "moved.gwad");
        store.arriving(maze());
    });
    const Installation done = store.install();
    REQUIRE(store.wasMet());
    REQUIRE(done.has_value());
    CHECK(done->id == idOf(cave()));
    CHECK(store.text(in("packages", cave())) == textOf(cave().bytes));
    CHECK(store.words() == Names{"walk.0 installed on", "cave.0 installed"});
}

TEST_CASE("the copy is read whole and at the full depth, and its hash is asked for",
          "[addons][store]") {
    InstallingStore store;
    std::vector<IntakeDepth> depths;
    std::vector<PackageId> asked;
    const PackageJudge judge = store.judge().judge;
    store.judge().judge = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
        depths.push_back(depth);
        asked.push_back(id);
        return judge(source, depth, id);
    };
    store.builder().switchedOn(walk());
    REQUIRE(store.open().store != nullptr);
    CHECK(store.arriving(cave()).install().has_value());
    CHECK(depths == std::vector{IntakeDepth::Full});
    CHECK(asked == std::vector{idOf(cave())});
}

TEST_CASE("a copy that changes before it is judged is refused with both hashes",
          "[addons][store]") {
    InstallingStore store;
    store.builder().switchedOn(walk());
    store.settleOnDisk();
    store.arriving(cave());
    PackageInstallRefusal expected;
    std::function<void()> change;
    SECTION("other bytes") {
        change = [&] { writeTextFile(store.waitingCopy(), textOf(maze().bytes)); };
        PackageRefusal reason{.code = AddonCode::FileIdentity};
        reason.values.at(0) = RefusalValue::ofText(cave().id);
        reason.values.at(1) = RefusalValue::ofText(maze().id);
        expected = ofTheSource(reason);
    }
    SECTION("no file") {
        change = [&] { std::filesystem::remove(store.waitingCopy()); };
        expected = ofTheStore(reasonOf(AddonCode::StoreUnwritable));
    }
    store.onceAt({.kind = StoreCallKind::Open, .nth = 5}, change);
    const PackageInstallRefusal refused = store.refusalThatChangesNothing();
    CHECK(store.wasMet());
    CHECK(refused.reason.code == expected.reason.code);
    CHECK(refused.reason.values == expected.reason.values);
    CHECK(refused.isAboutTheSource == expected.isAboutTheSource);
}

TEST_CASE("a package that the intake refuses leaves no entry and no file", "[addons][store]") {
    InstallingStore store;
    store.builder().switchedOn(walk());
    store.settleOnDisk();
    SECTION("no package") {
        const PackageInstallRefusal refused =
            store.arriving(std::vector<u8>{}).refusalThatChangesNothing();
        CHECK(refused.reason.code == AddonCode::ContainerTruncated);
        CHECK(refused.isAboutTheSource);
    }
    SECTION("a setting that the kind does not have") {
        const PackageInstallRefusal refused =
            store.arriving(walkWithAPace(R"("type":"number")")).refusalThatChangesNothing();
        CHECK(refused.reason.part == "addon.json");
        CHECK(refused.reason.place.has_value());
        CHECK(refused.isAboutTheSource);
    }
}

TEST_CASE("a judge without an answer, without memory or with a fault of its own installs nothing",
          "[addons][store]") {
    InstallingStore store;
    store.builder().switchedOn(walk());
    store.settleOnDisk();
    store.arriving(cave());
    PackageRefusal expected{.code = AddonCode::IntakeInternal,
                            .values = {RefusalValue::ofWord(AddonWord::S0)}};
    bool isAboutTheSource = true;
    const PackageJudge judge = store.judge().judge;
    SECTION("no answer") {
        store.judge().judge = [](PackageSource&, IntakeDepth, const PackageId&) {
            return JudgedPackage{};
        };
    }
    SECTION("no labels") {
        store.judge().judge = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
            JudgedPackage judged = judge(source, depth, id);
            judged.labels.reset();
            return judged;
        };
    }
    SECTION("no memory") {
        store.judge().judge = [](PackageSource&, IntakeDepth, const PackageId&) -> JudgedPackage {
            throw std::bad_alloc();
        };
        expected.code = AddonCode::IntakeMemory;
    }
    SECTION("a fault") {
        store.judge().judge = [](PackageSource&, IntakeDepth, const PackageId&) -> JudgedPackage {
            throw std::invalid_argument("no version");
        };
    }
    SECTION("labels past their bounds") {
        store.judge().judge = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
            JudgedPackage judged = judge(source, depth, id);
            judged.labels.value().title.clear();
            return judged;
        };
        expected = {.code = AddonCode::StoreUnpublishable};
        isAboutTheSource = false;
    }
    const PackageInstallRefusal refused = store.refusalThatChangesNothing();
    CHECK(refused.reason == expected);
    CHECK(refused.isAboutTheSource == isAboutTheSource);
}

TEST_CASE("a source that cannot be taken is told before any folder is made", "[addons][store]") {
    InstallingStore store;
    SECTION("it is not there") {
        const PackageInstallRefusal refused = store.refusalThatChangesNothing();
        CHECK(refused == ofTheSource(reasonOf(AddonCode::FileUnreadable, 2)));
    }
    SECTION("the drive has too little room") {
        store.arriving(cave());
        store.disk().answerFreeBytes(kSpare + cave().bytes.size() - 1);
        CHECK(store.refusalThatChangesNothing() ==
              ofTheStore(reasonOf(AddonCode::StoreNoSpace, kSpare + cave().bytes.size(),
                                  kSpare + cave().bytes.size() - 1)));
    }
    CHECK_FALSE(std::filesystem::exists(store.root()));
}

TEST_CASE("a file that lies in the store cannot be installed from there", "[addons][store]") {
    InstallingStore store;
    store.builder().received(lamp());
    store.settleOnDisk();
    const FolderSnapshot before = store.picture();
    const Installation refused =
        store.installFrom(store.root() / in("received", lamp()), store.root());
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == ofTheSource({.code = AddonCode::StoreSourceInside}));
    CHECK(store.picture() == before);
}

TEST_CASE("a store that does not open for writing takes no package", "[addons][store]") {
    InstallingStore store;
    store.arriving(cave());
    SECTION("another process holds it") {
        store.builder().switchedOn(walk());
        store.settleOnDisk();
        const StoreOpening holder = store.open();
        const Installation refused = store.install();
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.error() == ofTheStore({.code = AddonCode::StoreBusy}));
    }
    SECTION("it is somebody else's folder") {
        store.scratch().file("store/letter.txt", "mine");
        CHECK(store.refusalThatChangesNothing() == ofTheStore({.code = AddonCode::StoreNotAStore}));
    }
    SECTION("a later game wrote it") {
        store.builder()
            .file(kIndex, R"({"schema": 1, "minGame": [9, 0, 0], "packages": []})")
            .build();
        PackageInstallRefusal expected = ofTheStore({.code = AddonCode::StoreNewer});
        expected.neededGame = VersionNumbers{9, 0, 0};
        CHECK(store.refusalThatChangesNothing() == expected);
    }
    CHECK_FALSE(store.has(in("packages", cave())));
}

TEST_CASE("a store whose own repair could not be written takes no package", "[addons][store]") {
    InstallingStore store;
    store.builder().installed(walk()).package("packages", lamp()).withoutFolder("incoming").build();
    std::filesystem::remove(store.root() / in("packages", walk()));
    store.arriving(cave());
    store.disk().refuse({.kind = StoreCallKind::Create, .name = "index.json.new"}, kFull, 9);
    const std::string before = store.text(kIndex);
    const Installation refused = store.install();
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().reason == reasonOf(AddonCode::StoreUnwritable, kFull.number));
    CHECK_FALSE(refused.error().isAboutTheSource);
    CHECK(store.text(kIndex) == before);
    CHECK_FALSE(store.has("incoming"));
}

TEST_CASE("the note of a repaired list goes with the end of the install", "[addons][store]") {
    InstallingStore store;
    store.builder()
        .entry(entryOf(walk(), breakIt))
        .earlierEntry(entryOf(walk(), switchOn))
        .package("packages", walk())
        .build();
    SECTION("installed") {
        const Installation done = store.arriving(cave()).install();
        REQUIRE(done.has_value());
        REQUIRE(done->note.has_value());
        CHECK(done->note->code == AddonCode::StoreRepaired);
        CHECK(store.words() == Names{"walk.0 installed on", "cave.0 installed"});
    }
    SECTION("refused") {
        const Installation refused = store.arriving(std::vector<u8>{}).install();
        REQUIRE_FALSE(refused.has_value());
        REQUIRE(refused.error().note.has_value());
        CHECK(refused.error().note->code == AddonCode::StoreRepaired);
        CHECK(store.words() == Names{"walk.0 installed on"});
    }
}

TEST_CASE("an install into a store whose folder of packages is lost keeps every entry",
          "[addons][store]") {
    InstallingStore store;
    store.builder()
        .entry(entryOf(walk(), settle))
        .entry(entryOf(maze()))
        .withoutFolder("packages")
        .build();
    const StoreEntry kept = store.list().entries.front();
    REQUIRE(store.arriving(cave()).install().has_value());
    CHECK(store.words() == Names{"walk.0 installed on package.missing",
                                 "maze.0 installed package.missing", "cave.0 installed"});
    CHECK(store.open().store != nullptr);
    CHECK(store.words() == Names{"walk.0 installed on package.missing",
                                 "maze.0 installed package.missing", "cave.0 installed"});
    CHECK(store.list().entries.front().settings == kept.settings);
    CHECK(store.list().entries.front().carried == kept.carried);
}

TEST_CASE("a list of 256 entries takes no other, and those that are going count",
          "[addons][store]") {
    const usize entries = GENERATE(kMostEntries - 1, kMostEntries);
    CAPTURE(entries);
    InstallingStore store;
    for (usize number = 0; number < entries; ++number) {
        store.builder().entry(entryOf(SamplePackage::of(std::format("sample-{}", number)),
                                      [&](SampleEntry& entry) { entry.removing = number < 2; }));
    }
    store.builder().withoutFolder("packages").build();
    store.arriving(cave());
    const Installation answer = store.install();
    if (entries < kMostEntries) {
        CHECK(answer.has_value());
        CHECK(store.list().entries.size() == kMostEntries);
        return;
    }
    REQUIRE_FALSE(answer.has_value());
    CHECK(answer.error() ==
          ofTheStore(reasonOf(AddonCode::StoreFull, kMostEntries, kMostEntries, 2)));
    CHECK(store.list().entries.size() == kMostEntries);
    CHECK_FALSE(store.has(in("packages", cave())));
    CHECK(store.isNothingWaiting());
}

TEST_CASE("a package whose entry makes the list too long is refused with the length",
          "[addons][store]") {
    InstallingStore store;
    const std::string list = listOfLength(StoreLimits::kMostIndexBytes - 200);
    PackageInstallRefusal refused;
    SECTION("the list of the store") {
        store.builder().file(kIndex, list).package("packages", walk());
        store.settleOnDisk();
        refused = store.arriving(cave()).refusalThatChangesNothing();
    }
    SECTION("the list that the opening builds anew") {
        store.builder()
            .file(kIndex, "{")
            .file("index.json.previous", list)
            .package("packages", walk())
            .package("packages", maze())
            .build();
        const Installation answer = store.arriving(cave()).install();
        REQUIRE_FALSE(answer.has_value());
        refused = answer.error();
    }
    CHECK(refused.reason.code == AddonCode::StoreFull);
    CHECK(refused.reason.values.at(0).integer > s64{StoreLimits::kMostIndexBytes});
    CHECK(refused.reason.values.at(1) == RefusalValue::ofInteger(StoreLimits::kMostIndexBytes));
    CHECK(refused.reason.values.at(2) == RefusalValue::ofInteger(0));
    CHECK_FALSE(refused.isAboutTheSource);
}

TEST_CASE("whatever stands at the name of a new package stays and refuses the package",
          "[addons][store]") {
    const std::string folder = GENERATE("packages", "received");
    CAPTURE(folder);
    InstallingStore store;
    store.builder().switchedOn(walk()).build();
    const std::string name = "store/" + in(folder, cave());
    SECTION("a file with other content") {
        store.scratch().file(name, "mine");
    }
    SECTION("a folder") {
        store.scratch().folder(name);
    }
    SECTION("a link") {
        store.scratch().folder("elsewhere");
        REQUIRE(store.scratch().linkedFolder(name, store.home().parent_path() / "elsewhere"));
    }
    store.settleOnDisk();
    CHECK(store.arriving(cave()).refusalThatChangesNothing() ==
          ofTheStore({.code = AddonCode::StoreNameTaken}));
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("a name that cannot be looked at is told with the system's number", "[addons][store]") {
    const std::string folder = GENERATE("packages", "received");
    InstallingStore store;
    store.builder().switchedOn(walk());
    store.settleOnDisk();
    store.disk().refuse({.kind = StoreCallKind::Look, .name = in(folder, cave())}, kDenied);
    CHECK(store.arriving(cave()).refusalThatChangesNothing() ==
          ofTheStore(reasonOf(AddonCode::StoreUnwritable, kDenied.number)));
}

TEST_CASE("a name that differs only in case is taken where the system does not tell the case",
          "[addons][store]") {
    InstallingStore store;
    std::string other = cave().fileName();
    std::ranges::transform(other, other.begin(), [](char character) {
        const bool isSmall = character >= 'a' && character <= 'z';
        return isSmall ? static_cast<char>(character - 'a' + 'A') : character;
    });
    store.builder().switchedOn(walk()).file("packages/" + other, "mine");
    store.settleOnDisk();
#ifdef _WIN32
    CHECK(store.arriving(cave()).refusalThatChangesNothing() ==
          ofTheStore({.code = AddonCode::StoreNameTaken}));
#else
    CHECK(store.arriving(cave()).install().has_value());
    CHECK(store.text(in("packages", cave())) == textOf(cave().bytes));
#endif
    CHECK(store.text("packages/" + other) == "mine");
}

TEST_CASE("two packages that want one name are not both listed", "[addons][store]") {
    SamplePackage twin = cave();
    twin.id.back() = twin.id.back() == '0' ? '1' : '0';
    InstallingStore store;
    store.builder().entry(entryOf(twin)).withoutFolder("packages").build();
    const Installation refused = store.arriving(cave()).install();
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == ofTheStore({.code = AddonCode::StoreNameTaken}));
    CHECK(store.words() == Names{"cave.0 installed package.missing"});
}

TEST_CASE("an entry whose file cannot take its place leaves the list again", "[addons][store]") {
    InstallingStore store;
    store.builder().switchedOn(walk());
    store.settleOnDisk();
    const StoreIndexMemento before = store.list();
    store.arriving(cave());
    const test::ChosenCall move{.kind = StoreCallKind::MoveToFreeName};
    PackageRefusal expected;
    SECTION("the name was taken meanwhile") {
        store.disk().refuse(move, kExists);
        expected = {.code = AddonCode::StoreNameTaken};
    }
    SECTION("the disk is full") {
        store.disk().refuse(move, kFull);
        expected = reasonOf(AddonCode::StoreUnwritable, kFull.number);
    }
    SECTION("another program holds the copy") {
        store.disk().refuse(move, kDenied, kTriesToTheEnd);
        expected = reasonOf(AddonCode::StoreUnwritable, kDenied.number);
    }
    const Installation refused = store.install();
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == ofTheStore(expected));
    CHECK(store.list() == before);
    CHECK_FALSE(store.has(in("packages", cave())));
    CHECK(store.isNothingWaiting());
}

TEST_CASE("another program that holds the copy for a moment only delays the install",
          "[addons][store]") {
    InstallingStore store;
    store.builder().switchedOn(walk());
    store.settleOnDisk();
    store.arriving(cave());
    const test::ChosenCall held = GENERATE(test::ChosenCall{.kind = StoreCallKind::Open, .nth = 5},
                                           test::ChosenCall{.kind = StoreCallKind::MoveToFreeName});
    store.disk().refuse(held, kDenied, 3);
    CHECK(store.install().has_value());
    CHECK(store.words() == Names{"walk.0 installed on", "cave.0 installed"});
    CHECK(store.text(in("packages", cave())) == textOf(cave().bytes));
}

TEST_CASE("an entry that cannot leave the list is dropped by the next opening", "[addons][store]") {
    InstallingStore store;
    store.builder().switchedOn(walk());
    store.settleOnDisk();
    store.arriving(cave());
    store.disk().refuseWhile({.kind = StoreCallKind::MoveToFreeName}, kFull, [&] {
        store.disk().refuse({.kind = StoreCallKind::Create}, kDenied, kTriesToTheEnd);
        return true;
    });
    std::optional<Installation> refused;
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { refused = store.install(); });
    REQUIRE(refused.has_value());
    REQUIRE_FALSE(refused->has_value());
    CHECK(refused->error() == ofTheStore(reasonOf(AddonCode::StoreUnwritable, kFull.number)));
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().contains("next opening"));
    CHECK(store.words() == Names{"walk.0 installed on", "cave.0 installed"});
    CHECK(store.open().store != nullptr);
    CHECK(store.words() == Names{"walk.0 installed on"});
}

TEST_CASE("a package that the store holds already changes nothing", "[addons][store]") {
    const std::string_view state = GENERATE("installed", "received");
    CAPTURE(state);
    InstallingStore store;
    store.builder()
        .entry(entryOf(cave(),
                       [&](SampleEntry& entry) {
                           settle(entry);
                           entry.state = state;
                       }))
        .package(state == "installed" ? "packages" : "received", cave())
        .installed(walk());
    store.settleOnDisk();
    const FolderSnapshot before = store.picture();
    const Installation done = store.arriving(cave()).install();
    REQUIRE(done.has_value());
    CHECK(*done == InstalledPackage{.id = idOf(cave())});
    CHECK(store.picture() == before);
}

TEST_CASE("a package that is being removed is installed anew once its file is gone",
          "[addons][store]") {
    InstallingStore store;
    const SampleEntry going = entryOf(cave(), [](SampleEntry& entry) {
        markRemoved(entry);
        entry.settings = {{.name = "pace", .json = "3"}};
    });
    store.builder().entry(going).entry(entryOf(walk(), switchOn));
    SECTION("the folder was lost with the file") {
        store.builder().withoutFolder("packages").build();
        REQUIRE(store.arriving(cave()).install().has_value());
        CHECK(store.words() == Names{"walk.0 installed on package.missing", "cave.0 installed"});
        CHECK(store.list().entries.back().settings.empty());
        CHECK(store.has(in("packages", cave())));
    }
    SECTION("the file cannot be deleted yet") {
        store.builder().package("packages", cave()).package("packages", walk()).build();
        store.disk().refuse({.kind = StoreCallKind::Remove, .name = in("packages", cave())},
                            kDenied, kTriesToTheEnd);
        const Installation refused = store.arriving(cave()).install();
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.error() == ofTheStore({.code = AddonCode::StoreNameTaken}));
        CHECK(store.words() == Names{"cave.0 installed removing", "walk.0 installed on"});
    }
}

#ifdef _WIN32
TEST_CASE("a store with the longest root takes a package, and one unit more is too long",
          "[addons][store]") {
    const usize units = GENERATE(StoreLimits::kLongestRoot, StoreLimits::kLongestRoot + 1);
    CAPTURE(units);
    const SamplePackage longest = SamplePackage::of(std::string(32, 'a'));
    InstallingStore store;
    store.arriving(longest);
    const std::filesystem::path base = store.home().parent_path();
    const std::filesystem::path root = base / std::string(units - base.native().size() - 1, 'r');
    REQUIRE(root.native().size() == units);
    const Installation answer = store.installFrom(store.source(), root);
    REQUIRE(answer.has_value() == (units == StoreLimits::kLongestRoot));
    CHECK(std::filesystem::exists(root / in("packages", longest)) == answer.has_value());
    if (!answer) {
        CHECK(answer.error() == ofTheStore({.code = AddonCode::StorePathTooLong}));
    }
}
#endif
