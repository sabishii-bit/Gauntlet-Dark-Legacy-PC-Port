#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/StoreProbeFacade.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using namespace std::chrono_literals;
using test::FolderSnapshotBuilder;
using test::RecordingFileSystemProxy;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreFolderBuilder;

namespace {

using Pauses = std::vector<std::chrono::milliseconds>;
using ViewAnswer = Expected<StoreView, StoreRootRefusal>;
using Description = std::function<void(StoreFolderBuilder&)>;

constexpr VersionNumbers kGame{1, 2, 0};
constexpr SystemRefusal kFinal{.number = 1'117};
constexpr SystemRefusal kHeld{
    .number =
        std::ranges::find(kRefusalNumbers, RefusalMeaning::Held, &RefusalNumber::meaning)->number};
constexpr std::string_view kNewerSchema = R"({"schema":2,"minGame":[1,1,3],"packages":[]})";
constexpr std::string_view kNewerGame = R"({"schema":1,"minGame":[1,2,1],"packages":[]})";
constexpr FileLook kUnlooked{.presence = FilePresence::Unreadable, .length = 0, .refusal = kFinal};

FileLook lookWith(FilePresence presence) {
    return {.presence = presence, .length = 0, .refusal = std::nullopt};
}

const SamplePackage& walk() {
    static const SamplePackage kPackage = SamplePackage::of("walk");
    return kPackage;
}

const SamplePackage& maze() {
    static const SamplePackage kPackage = SamplePackage::of("maze");
    return kPackage;
}

std::string listOf(const std::vector<SampleEntry>& entries) {
    return StoreFolderBuilder::indexText(entries);
}

SampleEntry brokenEntry() {
    SampleEntry entry(maze());
    entry.state = "borrowed";
    return entry;
}

bool onlyReads(const StoreCall& call) {
    switch (call.kind) {
    case StoreCallKind::Look:
    case StoreCallKind::List:
    case StoreCallKind::ProbeLock: return true;
    case StoreCallKind::Open:
    case StoreCallKind::Read:
        return call.name.filename() == "index.json" || call.name.filename() == "index.json.new";
    default: return false;
    }
}

class ViewedStore {
public:
    explicit ViewedStore(std::string_view name)
        : m_scratch(name), m_installation(StorePathRuleChain::wholeRoot(m_scratch.path() / "home")),
          m_root(m_installation / kStoreRootName), m_disk(m_platform, m_root) {
        m_scratch.folder("home");
        m_clock.setDay(test::kSampleDay);
    }
    ViewedStore(std::string_view name, const Description& describe) : ViewedStore(name) {
        StoreFolderBuilder builder(m_root);
        describe(builder);
        builder.build();
    }

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    const std::filesystem::path& root() const { return m_root; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    test::StoreClockProxy& clock() { return m_clock; }

    ViewAnswer
    answerWhileItChanges(const std::optional<std::filesystem::path>& named = std::nullopt) {
        const usize before = m_disk.calls().size();
        ViewAnswer answer = StoreConditionFacade(m_disk, m_clock, m_installation, kGame,
                                                 RefusalPatience::TriesAgain)
                                .view(named);
        CHECK(std::ranges::all_of(m_disk.calls().begin() + static_cast<std::ptrdiff_t>(before),
                                  m_disk.calls().end(), onlyReads));
        return answer;
    }

    ViewAnswer answer(const std::optional<std::filesystem::path>& named = std::nullopt) {
        const test::FolderSnapshot before = FolderSnapshotBuilder::build(m_scratch.path());
        ViewAnswer answer = answerWhileItChanges(named);
        CHECK(FolderSnapshotBuilder::build(m_scratch.path()) == before);
        return answer;
    }

    StoreView view(const std::optional<std::filesystem::path>& named = std::nullopt) {
        const ViewAnswer answered = answer(named);
        REQUIRE(answered.has_value());
        return *answered;
    }

    usize count(StoreCallKind kind) const {
        return static_cast<usize>(std::ranges::count(m_disk.calls(), kind, &StoreCall::kind));
    }

private:
    test::HostileFolderBuilder m_scratch;
    std::filesystem::path m_installation;
    std::filesystem::path m_root;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    test::StoreClockProxy m_clock;
};

std::vector<std::string> addonsIn(const StoreView& view) {
    std::vector<std::string> addons;
    addons.reserve(view.index.entries.size());
    for (const StoreEntry& entry : view.index.entries) {
        addons.emplace_back(entry.addon.text());
    }
    return addons;
}

void checkSound(const StoreView& view) {
    CHECK(view.condition == StoreCondition::Sound);
    CHECK_FALSE(view.code.has_value());
    CHECK_FALSE(view.refusal.has_value());
    CHECK_FALSE(view.neededGame.has_value());
    CHECK_FALSE(view.lockHeld);
    CHECK(view.writable);
}

void checkWithoutEntries(const StoreView& view, StoreCondition condition, AddonCode code) {
    CHECK(view.condition == condition);
    CHECK(view.code == code);
    CHECK(view.index.entries.empty());
    CHECK(view.untaken == 0);
}

void checkUnreachable(ViewedStore& store, AddonCode code,
                      const std::optional<SystemRefusal>& refusal = std::nullopt,
                      const std::optional<std::filesystem::path>& named = std::nullopt) {
    const usize probes = store.count(StoreCallKind::ProbeLock);
    const usize opened = store.count(StoreCallKind::Open);
    const StoreView view = store.view(named);
    checkWithoutEntries(view, StoreCondition::Unreadable, code);
    CHECK(view.refusal == refusal);
    CHECK_FALSE(view.writable);
    CHECK_FALSE(view.lockHeld);
    CHECK(store.count(StoreCallKind::ProbeLock) == probes);
    CHECK(store.count(StoreCallKind::Open) == opened);
}

} // namespace

TEST_CASE("without its folder there is no store, and looking for one makes and locks nothing",
          "[addons][store]") {
    ViewedStore store("view-none");
    const std::optional<std::filesystem::path> named =
        GENERATE(false, true) ? std::optional(store.root().parent_path().parent_path() / "new")
                              : std::nullopt;

    const StoreView view = store.view(named);

    CHECK(view.condition == StoreCondition::None);
    CHECK_FALSE(view.code.has_value());
    CHECK(view.writable);
    CHECK_FALSE(view.lockHeld);
    CHECK(view.index.entries.empty());
    CHECK(view.untaken == 0);
    CHECK(store.count(StoreCallKind::ProbeLock) == 0);
    CHECK(store.count(StoreCallKind::Open) == 0);
}

TEST_CASE("a store that nothing was put into yet is sound and empty", "[addons][store]") {
    ViewedStore store("view-empty");
    const bool wasOpened = GENERATE(false, true);
    if (wasOpened) {
        store.scratch().file("home/addons/lock").folder("home/addons/packages");
    } else {
        store.scratch().folder("home/addons");
    }

    const StoreView view = store.view();

    checkSound(view);
    CHECK(view.index == StoreIndexMemento{});
    CHECK(view.untaken == 0);
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a sound list is given as it was written, whatever became of its files",
          "[addons][store]") {
    SampleEntry lost(maze());
    lost.enabled = true;
    lost.problem = "package.corrupt";
    ViewedStore store("view-sound",
                      [&](StoreFolderBuilder& builder) { builder.installed(walk()).entry(lost); });

    const StoreView view = store.view();

    checkSound(view);
    CHECK(addonsIn(view) == std::vector<std::string>{"walk", "maze"});
    REQUIRE(view.index.entries.size() == 2);
    CHECK(view.index.entries.back().enabled);
    CHECK(view.index.entries.back().problem == "package.corrupt");
    CHECK(view.untaken == 0);
}

TEST_CASE("a store that is named by its folder is looked at as the one beside the game is",
          "[addons][store]") {
    ViewedStore store("view-named");
    const std::filesystem::path elsewhere = store.scratch().path() / "elsewhere";
    StoreFolderBuilder(elsewhere).installed(walk()).build();

    const StoreView view = store.view(elsewhere);

    checkSound(view);
    CHECK(addonsIn(view) == std::vector<std::string>{"walk"});
    CHECK(store.view().condition == StoreCondition::None);
}

TEST_CASE("beside a sound list the files that no entry owns are counted and not read",
          "[addons][store]") {
    const bool hasIndex = GENERATE(true, false);
    ViewedStore store("view-untaken", [&](StoreFolderBuilder& builder) {
        builder.file("packages/letter.txt", "mine")
            .file("received/MAZE.gwad", "mine")
            .file("incoming/letter.txt", "mine")
            .file("notes.txt", "mine");
        if (hasIndex) {
            builder.installed(walk()).tombstone(maze()).package("received",
                                                                SamplePackage::of("hill"));
        } else {
            builder.withoutIndex();
        }
    });
    store.scratch().folder("home/addons/packages/letters");

    const StoreView view = store.view();

    checkSound(view);
    CHECK(view.index.entries.size() == (hasIndex ? 2 : 0));
    CHECK(view.untaken == (hasIndex ? 3 : 2));
}

TEST_CASE("a whole list that waits for its name is read where it is", "[addons][store]") {
    ViewedStore store("view-pending", [](StoreFolderBuilder& builder) {
        builder.installed(walk()).withoutIndex().file("index.json.new",
                                                      listOf({SampleEntry(walk())}));
    });

    const StoreView view = store.view();

    checkSound(view);
    CHECK(addonsIn(view) == std::vector<std::string>{"walk"});
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("packages without a list are a damaged store, told after a second look",
          "[addons][store]") {
    const std::string_view folder = GENERATE("packages", "received");
    const bool hasHalfAList = GENERATE(false, true);
    CAPTURE(folder, hasHalfAList);
    ViewedStore store("view-lost", [&](StoreFolderBuilder& builder) {
        builder.withoutIndex().package(folder, walk());
        if (hasHalfAList) {
            builder.file("index.json.new", "{");
        }
    });

    const StoreView view = store.view();

    checkWithoutEntries(view, StoreCondition::Damaged, AddonCode::StoreDamaged);
    CHECK(view.writable);
    CHECK(store.clock().pauses() == Pauses{200ms});
}

TEST_CASE("a list that a writer puts in place between two looks is not missing",
          "[addons][store]") {
    ViewedStore store("view-appears", [](StoreFolderBuilder& builder) {
        builder.withoutIndex().package("packages", walk());
    });
    store.clock().meetAtEachWait([&](std::chrono::milliseconds) {
        writeTextFile(store.root() / "index.json", listOf({SampleEntry(walk())}));
    });

    const ViewAnswer answer = store.answerWhileItChanges();

    REQUIRE(answer.has_value());
    checkSound(*answer);
    CHECK(addonsIn(*answer) == std::vector<std::string>{"walk"});
}

TEST_CASE("a look that is stopped before its second half calls no store damaged",
          "[addons][store]") {
    ViewedStore store("view-stopped", [](StoreFolderBuilder& builder) {
        builder.withoutIndex().package("packages", walk());
    });
    store.clock().stop();

    checkWithoutEntries(store.view(), StoreCondition::Unreadable, AddonCode::StoreIndexUnreadable);
}

TEST_CASE("a damaged list gives the entries that read soundly and counts no stranger",
          "[addons][store]") {
    const std::string name = GENERATE("index.json", "index.json.new");
    CAPTURE(name);
    ViewedStore store("view-damaged", [&](StoreFolderBuilder& builder) {
        builder.withoutIndex()
            .package("packages", walk())
            .package("packages", maze())
            .file("packages/letter.txt", "mine")
            .file(name, listOf({brokenEntry(), SampleEntry(walk())}));
    });

    const StoreView view = store.view();

    CHECK(view.condition == StoreCondition::Damaged);
    CHECK(view.code == AddonCode::StoreDamaged);
    CHECK(addonsIn(view) == std::vector<std::string>{"walk"});
    CHECK(view.untaken == 0);
    CHECK(view.writable);
}

TEST_CASE("a list that breaks as a whole is damaged and gives no entry", "[addons][store]") {
    const std::string text = GENERATE("[]", "{");
    CAPTURE(text);
    ViewedStore store("view-broken", [&](StoreFolderBuilder& builder) {
        builder.package("packages", walk()).file("index.json", text);
    });

    checkWithoutEntries(store.view(), StoreCondition::Damaged, AddonCode::StoreDamaged);
}

TEST_CASE("a list of a later game is newer, with the game that it needs", "[addons][store]") {
    const bool isLaterSchema = GENERATE(true, false);
    ViewedStore store("view-newer", [&](StoreFolderBuilder& builder) {
        builder.package("packages", walk())
            .file("index.json", isLaterSchema ? kNewerSchema : kNewerGame);
    });

    const StoreView view = store.view();

    checkWithoutEntries(view, StoreCondition::Newer, AddonCode::StoreNewer);
    CHECK(view.neededGame ==
          (isLaterSchema ? std::nullopt : std::optional(VersionNumbers{1, 2, 1})));
    CHECK(view.writable);
}

TEST_CASE("a list that the system refuses is unreadable, and one kept elsewhere is not local",
          "[addons][store]") {
    ViewedStore store("view-out-of-reach", [](StoreFolderBuilder& builder) {
        builder.installed(walk()).file("packages/letter.txt", "mine");
    });

    SECTION("refused") {
        store.disk().refuse({.kind = StoreCallKind::Open, .name = "index.json"}, kFinal);
        const StoreView view = store.view();
        checkWithoutEntries(view, StoreCondition::Unreadable, AddonCode::StoreIndexUnreadable);
        CHECK(view.refusal == kFinal);
        CHECK(view.writable);
    }
    SECTION("held for a moment only") {
        store.disk().refuse({.kind = StoreCallKind::Open, .name = "index.json"}, kHeld, 3);
        checkSound(store.view());
        CHECK(store.clock().pauses() == Pauses(3, 200ms));
    }
    SECTION("a placeholder") {
        store.disk().answerLook("index.json", lookWith(FilePresence::NotLocal));
        const StoreView view = store.view();
        checkWithoutEntries(view, StoreCondition::NotLocal, AddonCode::StoreIndexNotLocal);
        CHECK(view.writable);
        CHECK(store.count(StoreCallKind::Open) == 0);
    }
}

TEST_CASE("a list under another case of its name is unreadable and stays untouched",
          "[addons][store]") {
    ViewedStore store("view-other-case", [](StoreFolderBuilder& builder) {
        builder.withoutIndex().file("INDEX.JSON", listOf({SampleEntry(walk())}));
    });
    store.disk().answerLook("index.json", lookWith(FilePresence::File));

    checkWithoutEntries(store.view(), StoreCondition::Unreadable, AddonCode::StoreNameTaken);
}

TEST_CASE("a store behind a link is unreadable, and nothing is looked for behind it",
          "[addons][store]") {
    ViewedStore store("view-link");
    StoreFolderBuilder(store.scratch().path() / "outside").installed(walk()).build();
    const std::string name = GENERATE("", "/packages", "/received", "/incoming");
    CAPTURE(name);
    if (!name.empty()) {
        store.scratch().file("home/addons/lock").file("home/addons/index.json", listOf({}));
    }
    REQUIRE(store.scratch().linkedFolder("home/addons" + name, store.scratch().path() / "outside"));

    checkUnreachable(store, AddonCode::StoreLink);
}

TEST_CASE("a root that is no folder or cannot be looked at is an unreadable store",
          "[addons][store]") {
    ViewedStore store("view-root");

    SECTION("a file") {
        store.scratch().file("home/addons", "x");
        checkUnreachable(store, AddonCode::StoreUnwritable);
    }
    SECTION("refused by the system") {
        store.scratch().folder("home/addons");
        store.disk().answerLook(".", kUnlooked);
        checkUnreachable(store, AddonCode::StoreUnwritable, kFinal);
    }
}

TEST_CASE("a root whose path is too long is an unreadable store and is never looked at",
          "[addons][store]") {
    ViewedStore store("view-long");
    const std::filesystem::path longer = store.scratch().path() / std::string(196, 'a');

#ifdef _WIN32
    checkUnreachable(store, AddonCode::StorePathTooLong, std::nullopt, longer);
    CHECK(store.disk().calls().empty());
#else
    CHECK(store.view(longer).condition == StoreCondition::None);
#endif
}

TEST_CASE("a folder that may not be a store is refused and has no condition", "[addons][store]") {
    ViewedStore store("view-refused");
    store.scratch().file("letters/index.json", listOf({SampleEntry(walk())}));
    const std::map<std::string, AddonCode> refused{{"home", AddonCode::StoreRootRefused},
                                                   {"letters", AddonCode::StoreNotAStore}};

    for (const auto& [name, code] : refused) {
        CAPTURE(name);
        const ViewAnswer answer = store.answer(store.scratch().path() / name);
        REQUIRE_FALSE(answer.has_value());
        CHECK(answer.error() == StoreRootRefusal{.code = code});
    }
    CHECK(store.count(StoreCallKind::Open) == 0);
    CHECK(store.count(StoreCallKind::ProbeLock) == 0);
}

TEST_CASE("a store that a game holds is told so at once, with its list", "[addons][store]") {
    ViewedStore store("view-held", [](StoreFolderBuilder& builder) { builder.installed(walk()); });
    test::StoreProbeFacade game(store.root() / "lock");
    REQUIRE(game.holds());

    const StoreView held = store.view();
    CHECK(held.lockHeld);
    CHECK(held.writable);
    CHECK(held.condition == StoreCondition::Sound);
    CHECK(addonsIn(held) == std::vector<std::string>{"walk"});
    CHECK(store.count(StoreCallKind::ProbeLock) == 1);
    CHECK(store.clock().pauses().empty());

    game.release();
    checkSound(store.view());
}

TEST_CASE("a lock file that cannot be written is told beside every other word", "[addons][store]") {
    ViewedStore store("view-not-writable",
                      [](StoreFolderBuilder& builder) { builder.installed(walk()); });

    SECTION("the system refuses it") {
        store.disk().refuse({.kind = StoreCallKind::ProbeLock}, kFinal);
        const StoreView view = store.view();
        CHECK_FALSE(view.writable);
        CHECK_FALSE(view.lockHeld);
        CHECK(addonsIn(view) == std::vector<std::string>{"walk"});
    }
    SECTION("something else has its name") {
        REQUIRE(std::filesystem::remove(store.root() / "lock"));
        store.scratch().folder("home/addons/lock");
        const StoreView view = store.view();
        CHECK_FALSE(view.writable);
        CHECK(view.condition == StoreCondition::Sound);
        CHECK_FALSE(view.code.has_value());
        CHECK(view.index.entries.size() == 1);
    }
    SECTION("there is none") {
        REQUIRE(std::filesystem::remove(store.root() / "lock"));
        checkSound(store.view());
        CHECK_FALSE(std::filesystem::exists(store.root() / "lock"));
    }
}

TEST_CASE("a look in each pause of a writer costs the writer none of its tries",
          "[addons][store]") {
    ViewedStore store("view-beside-writer",
                      [](StoreFolderBuilder& builder) { builder.installed(walk()); });
    PlatformStoreFileSystemAdapter platform;
    const StoreFolderFacade folder(platform, store.root());
    test::StoreClockProxy clockOfTheGame;
    StoreLockTaking game = StoreLockProxy::take(folder, clockOfTheGame, StoreLockRequest{});
    REQUIRE(game.lock != nullptr);

    std::vector<bool> seenHeld;
    test::StoreClockProxy clockOfTheWriter;
    clockOfTheWriter.meetAtEachWait([&](std::chrono::milliseconds) {
        if (seenHeld.size() == 3) {
            game.lock.reset();
        }
        seenHeld.push_back(store.view().lockHeld);
    });
    const StoreLockTaking writer =
        StoreLockProxy::take(folder, clockOfTheWriter, StoreLockRequest{});

    CHECK(writer.lock != nullptr);
    CHECK(seenHeld == std::vector<bool>{true, true, true, false});
    CHECK(clockOfTheWriter.pauses().size() == 4);
}
