#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/IndexShapeVisitor.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "ReadDenied.h"

using namespace gdl;
using namespace std::chrono_literals;
using test::FolderSnapshotBuilder;
using test::ListAfterwards;
using test::RecordingFileSystemProxy;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreFolderBuilder;

namespace {

using Pauses = std::vector<std::chrono::milliseconds>;
using Kinds = std::vector<StoreCallKind>;

const std::vector<test::StepComplaint> kNoComplaints;

constexpr VersionNumbers kGame{1, 2, 0};
constexpr usize kTriesInEightSeconds = 41;
constexpr std::string_view kNewerSchema = R"({"schema":2,"minGame":[1,1,3],"packages":[]})";
constexpr std::string_view kNewerGame = R"({"schema":1,"minGame":[1,2,1],"packages":[]})";

constexpr SystemRefusal refusalOf(RefusalMeaning meaning) {
    return {.number = std::ranges::find(kRefusalNumbers, meaning, &RefusalNumber::meaning)->number};
}

constexpr SystemRefusal kHeld = refusalOf(RefusalMeaning::Held);
constexpr SystemRefusal kFinal{.number = 1'117};

FileLook lookWith(FilePresence presence) {
    return {.presence = presence, .length = 0, .refusal = std::nullopt};
}

const SamplePackage& walk() {
    static const SamplePackage kPackage = SamplePackage::of("walk");
    return kPackage;
}

std::string listOfWalk() {
    const std::vector<SampleEntry> entries{SampleEntry(walk())};
    return StoreFolderBuilder::indexText(entries);
}

std::string emptyList() {
    return StoreFolderBuilder::indexText({});
}

class LoadedStore {
public:
    LoadedStore(std::string_view name, const std::function<void(StoreFolderBuilder&)>& describe)
        : m_scratch(name), m_root(StorePathRuleChain::wholeRoot(m_scratch.path() / "store")),
          m_disk(m_platform, m_root), m_folder(m_disk, m_root) {
        StoreFolderBuilder builder(m_root);
        describe(builder);
        builder.build();
        m_clock.setDay(test::kSampleDay);
    }

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    const std::filesystem::path& root() const { return m_root; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    test::StoreClockProxy& clock() { return m_clock; }

    void write(std::string_view name, std::string_view text) const {
        writeTextFile(m_root / name, text);
    }

    IndexLoadChain chain(RefusalPatience patience = RefusalPatience::TriesAgain) {
        return {m_folder, m_clock, kGame, patience};
    }

    IndexLoading load(RefusalPatience patience = RefusalPatience::TriesAgain) {
        const test::FolderSnapshot before = FolderSnapshotBuilder::build(m_root);
        IndexLoading loading = chain(patience).load();
        CHECK(FolderSnapshotBuilder::build(m_root) == before);
        return loading;
    }

    Kinds kinds() const {
        Kinds kinds;
        for (const StoreCall& call : m_disk.calls()) {
            kinds.push_back(call.kind);
        }
        return kinds;
    }

    usize count(StoreCallKind kind) const {
        return static_cast<usize>(std::ranges::count(m_disk.calls(), kind, &StoreCall::kind));
    }

private:
    test::HostileFolderBuilder m_scratch;
    std::filesystem::path m_root;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_folder;
    test::StoreClockProxy m_clock;
};

void checkOutOfReach(const IndexLoading& loading, IndexStanding standing, AddonCode code) {
    CHECK(loading.standing == standing);
    CHECK(loading.code() == code);
    CHECK(loading.pending == PendingIndex::LeftAlone);
    CHECK(loading.reading.index.entries.empty());
}

} // namespace

TEST_CASE("a sound list is read once, and the bytes it was read from are told", "[addons][store]") {
    LoadedStore store("load-sound", [](StoreFolderBuilder& builder) { builder.installed(walk()); });

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Sound);
    CHECK(loading.pending == PendingIndex::None);
    CHECK_FALSE(loading.code().has_value());
    CHECK_FALSE(loading.refusal.has_value());
    CHECK(loading.text == listOfWalk());
    CHECK(loading.reading.dropped == 0);
    REQUIRE(loading.reading.index.entries.size() == 1);
    CHECK(loading.reading.index.entries.front().addon.text() == "walk");
    CHECK(store.kinds() == Kinds{StoreCallKind::List, StoreCallKind::Open, StoreCallKind::Read});
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("no day of a list lies after today", "[addons][store]") {
    constexpr u32 kToday = test::kSampleDay - 2;
    LoadedStore store("load-days", [](StoreFolderBuilder& builder) { builder.installed(walk()); });
    store.clock().setDay(kToday);

    const IndexLoading loading = store.load();

    REQUIRE(loading.reading.index.entries.size() == 1);
    CHECK(loading.reading.index.entries.front().addedDay == kToday);
    CHECK(loading.reading.index.entries.front().usedDay == kToday);
}

TEST_CASE("a list with a broken entry is sound without it, and its bytes are kept",
          "[addons][store]") {
    SampleEntry broken(walk());
    broken.state = "borrowed";
    const std::string text = StoreFolderBuilder::indexText(std::vector<SampleEntry>{broken});
    LoadedStore store("load-dropped",
                      [&](StoreFolderBuilder& builder) { builder.file("index.json", text); });

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Sound);
    CHECK(loading.reading.dropped == 1);
    CHECK(loading.reading.index.entries.empty());
    CHECK(loading.text == text);
}

TEST_CASE("beside a list that was read, whatever waits for its name is a leftover",
          "[addons][store]") {
    const std::string index = GENERATE(std::string(), std::string("[]"));
    const std::string pending = GENERATE(std::string("{"), listOfWalk(), std::string(kNewerGame));
    CAPTURE(index, pending);
    LoadedStore store("load-leftover", [&](StoreFolderBuilder& builder) {
        builder.file("index.json", index.empty() ? emptyList() : index)
            .file("index.json.new", pending);
    });

    const IndexLoading loading = store.load();

    CHECK(loading.standing == (index.empty() ? IndexStanding::Sound : IndexStanding::Damaged));
    CHECK(loading.pending == PendingIndex::Stale);
    CHECK(loading.reading.index.entries.empty());
    CHECK(store.count(StoreCallKind::Open) == 1);
}

TEST_CASE("what stands at the waiting name is a leftover only where a file or a link can go",
          "[addons][store]") {
    struct Row {
        FilePresence presence;
        PendingIndex pending;
    };
    const Row row = GENERATE(Row{FilePresence::File, PendingIndex::Stale},
                             Row{FilePresence::Link, PendingIndex::Stale},
                             Row{FilePresence::NotLocal, PendingIndex::Stale},
                             Row{FilePresence::Absent, PendingIndex::None},
                             Row{FilePresence::FolderAbsent, PendingIndex::None},
                             Row{FilePresence::Folder, PendingIndex::LeftAlone},
                             Row{FilePresence::Other, PendingIndex::LeftAlone},
                             Row{FilePresence::Unreadable, PendingIndex::LeftAlone});
    CAPTURE(row.presence);
    LoadedStore store("load-waiting-name",
                      [](StoreFolderBuilder& builder) { builder.file("index.json.new", "{"); });
    store.disk().answerLook("index.json.new", lookWith(row.presence));

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Sound);
    CHECK(loading.pending == row.pending);
}

TEST_CASE("without a list, a whole one that waits for its name is the list", "[addons][store]") {
    LoadedStore store("load-pending", [](StoreFolderBuilder& builder) {
        builder.installed(walk()).withoutIndex().file("index.json.new", listOfWalk());
    });

    const IndexLoading read = store.load();

    CHECK(read.standing == IndexStanding::Sound);
    CHECK(read.pending == PendingIndex::IsTheIndex);
    CHECK(read.text == listOfWalk());
    CHECK(read.reading.index.entries.size() == 1);
    CHECK_FALSE(read.code().has_value());
    CHECK(store.kinds() == Kinds{StoreCallKind::List, StoreCallKind::Open, StoreCallKind::Read});

    CHECK(store.chain().putPendingInPlace().isDone());
    CHECK(readTextFile(store.root() / "index.json") == listOfWalk());
    const IndexLoading named = store.load();
    CHECK(named.standing == IndexStanding::Sound);
    CHECK(named.pending == PendingIndex::None);
    CHECK(named.reading.index == read.reading.index);
}

TEST_CASE("a waiting list never takes the place of a file that has the name", "[addons][store]") {
    LoadedStore store("load-pending-taken", [](StoreFolderBuilder& builder) {
        builder.file("index.json.new", listOfWalk());
    });
    const test::FolderSnapshot before = FolderSnapshotBuilder::build(store.root());

    CHECK(store.chain().putPendingInPlace().outcome == FileChangeOutcome::NameTaken);
    CHECK(FolderSnapshotBuilder::build(store.root()) == before);
    CHECK(store.count(StoreCallKind::FlushFolder) == 0);
}

TEST_CASE("a stop at any step of taking up a waiting list loses nothing", "[addons][store]") {
    test::StoreActPlan plan;
    plan.lay = [](const std::filesystem::path& root) {
        StoreFolderBuilder(root)
            .installed(walk())
            .withoutIndex()
            .file("index.json.new", listOfWalk())
            .build();
    };
    plan.act = [](const test::StoreStage& stage) -> test::StoreActEnd {
        const StoreFolderFacade folder(stage.fileSystem, stage.root);
        const IndexLoadChain chain(folder, stage.clock, kGame, RefusalPatience::TriesAgain);
        const IndexLoading loading = chain.load();
        if (loading.standing != IndexStanding::Sound) {
            return {.succeeds = false, .code = "store.index-unreadable"};
        }
        const bool isNamed =
            loading.pending != PendingIndex::IsTheIndex || chain.putPendingInPlace().isDone();
        return {.succeeds = isNamed, .code = isNamed ? "" : "store.unwritable"};
    };
    const test::PlannedRefusalEnd unreadable{.code = "store.index-unreadable"};
    plan.calls = {
        {.kind = StoreCallKind::List, .names = ".", .refused = unreadable},
        {.kind = StoreCallKind::Open, .names = "index.json.new", .refused = unreadable},
        {.kind = StoreCallKind::Read,
         .names = "index.json.new",
         .refused = unreadable,
         .tries = kTriesInEightSeconds},
        {.kind = StoreCallKind::MoveToFreeName,
         .names = "index.json.new > index.json",
         .afterStop = ListAfterwards::AsAfter},
        {.kind = StoreCallKind::FlushFolder,
         .names = ".",
         .afterStop = ListAfterwards::AsAfter,
         .refused = {
             .code = "", .succeeds = true, .endsTheAct = false, .list = ListAfterwards::AsAfter}}};
    plan.patience = RefusalPatience::TriesAgain;

    const test::StepReport report = test::StoreStepIterator::iterate(plan);

    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 18);
}

TEST_CASE("without a list and without packages the store is empty", "[addons][store]") {
    LoadedStore store("load-empty", [](StoreFolderBuilder& builder) {
        builder.withoutIndex()
            .file("packages/letter.txt", "mine")
            .file("received/MAZE-0123456789ABCDEF.GWAD", "mine")
            .file("incoming/maze-0123456789abcdef.gwad", "mine");
    });
    store.scratch().folder("store/packages/maze-0123456789abcdef.gwad");

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Empty);
    CHECK(loading.pending == PendingIndex::None);
    CHECK(loading.reading.verdict == IndexVerdict::Sound);
    CHECK(loading.reading.index == StoreIndexMemento{});
    CHECK_FALSE(loading.code().has_value());
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a store that is not there yet, or has no folders yet, is empty", "[addons][store]") {
    LoadedStore store("load-no-folders", [](StoreFolderBuilder& builder) {
        builder.withoutIndex()
            .withoutFolder("packages")
            .withoutFolder("received")
            .withoutFolder("incoming");
    });
    CHECK(store.load().standing == IndexStanding::Empty);

    const StoreFolderFacade nowhere(store.disk(), store.root() / "nowhere");
    const IndexLoading loading = IndexLoadChain(nowhere, store.clock(), kGame).load();
    CHECK(loading.standing == IndexStanding::Empty);
    CHECK(loading.pending == PendingIndex::None);
}

TEST_CASE("without a list but with packages in either folder the list is lost", "[addons][store]") {
    const std::string_view folder = GENERATE("packages", "received");
    const FilePresence presence = GENERATE(FilePresence::File, FilePresence::Link,
                                           FilePresence::NotLocal, FilePresence::Unreadable);
    CAPTURE(folder, presence);
    LoadedStore store("load-lost", [&](StoreFolderBuilder& builder) {
        builder.withoutIndex().package(folder, walk());
    });
    store.disk().answerLook(std::filesystem::path(folder) / walk().fileName(), lookWith(presence));

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Lost);
    CHECK(loading.pending == PendingIndex::None);
    CHECK_FALSE(loading.code().has_value());
    CHECK(store.count(StoreCallKind::Open) == 0);
}

TEST_CASE("a folder that cannot be listed may hold packages, and one that is absent does not",
          "[addons][store]") {
    const std::string folder = GENERATE("packages", "received");
    CAPTURE(folder);
    LoadedStore store("load-unlisted", [&](StoreFolderBuilder& builder) {
        builder.withoutIndex().withoutFolder(folder);
    });
    CHECK(store.load().standing == IndexStanding::Empty);

    store.disk().refuse({.kind = StoreCallKind::List, .name = folder}, kFinal);
    CHECK(store.load().standing == IndexStanding::Lost);
}

TEST_CASE("a waiting file that is no whole list is a leftover, and is read only once",
          "[addons][store]") {
    const std::string text = GENERATE(std::string(), std::string("{"), std::string("[]"),
                                      std::string(StoreLimits::kMostIndexBytes + 1, ' '));
    const bool holdsAPackage = GENERATE(false, true);
    CAPTURE(text.size(), holdsAPackage);
    LoadedStore store("load-pending-broken", [&](StoreFolderBuilder& builder) {
        builder.withoutIndex().file("index.json.new", text);
        if (holdsAPackage) {
            builder.package("packages", walk());
        }
    });

    const IndexLoading loading = store.load();

    CHECK(loading.standing == (holdsAPackage ? IndexStanding::Lost : IndexStanding::Empty));
    CHECK(loading.pending == PendingIndex::Stale);
    CHECK(store.count(StoreCallKind::Read) == 1);
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a waiting placeholder or link is a leftover that is never opened", "[addons][store]") {
    const FilePresence presence = GENERATE(FilePresence::NotLocal, FilePresence::Link);
    LoadedStore store("load-pending-away", [](StoreFolderBuilder& builder) {
        builder.withoutIndex().file("index.json.new", listOfWalk());
    });
    store.disk().answerLook("index.json.new", lookWith(presence));

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Empty);
    CHECK(loading.pending == PendingIndex::Stale);
    CHECK(store.count(StoreCallKind::Open) == 0);
}

TEST_CASE("a waiting list of a later game, or one that cannot be read, is not given up",
          "[addons][store]") {
    LoadedStore store("load-pending-kept", [](StoreFolderBuilder& builder) {
        builder.withoutIndex().package("packages", walk()).file("index.json.new", kNewerGame);
    });
    checkOutOfReach(store.load(), IndexStanding::Newer, AddonCode::StoreNewer);

    store.disk().refuse({.kind = StoreCallKind::Open, .name = "index.json.new"}, kFinal);
    const IndexLoading refused = store.load();
    checkOutOfReach(refused, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK(refused.refusal == kFinal);
}

TEST_CASE("a list that is not on this device is never opened", "[addons][store]") {
    LoadedStore store("load-placeholder", [](StoreFolderBuilder& builder) {
        builder.installed(walk()).file("index.json.new", listOfWalk());
    });
    store.disk().answerLook("index.json", lookWith(FilePresence::NotLocal));

    const IndexLoading loading = store.load();

    checkOutOfReach(loading, IndexStanding::NotLocal, AddonCode::StoreIndexNotLocal);
    CHECK(store.kinds() == Kinds{StoreCallKind::List});
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a list of a later game is told with the game it needs and left alone",
          "[addons][store]") {
    const bool isLaterSchema = GENERATE(true, false);
    LoadedStore store("load-newer", [&](StoreFolderBuilder& builder) {
        builder.package("packages", walk())
            .file("index.json", isLaterSchema ? kNewerSchema : kNewerGame)
            .file("index.json.new", listOfWalk());
    });

    const IndexLoading loading = store.load();

    checkOutOfReach(loading, IndexStanding::Newer, AddonCode::StoreNewer);
    CHECK(loading.reading.neededGame ==
          (isLaterSchema ? std::nullopt : std::optional(VersionNumbers{1, 2, 1})));
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a link, a folder or a device at the name of the list is unreadable and never opened",
          "[addons][store]") {
    const FilePresence presence =
        GENERATE(FilePresence::Link, FilePresence::Folder, FilePresence::Other);
    CAPTURE(presence);
    LoadedStore store("load-no-file",
                      [](StoreFolderBuilder& builder) { builder.installed(walk()); });
    store.disk().answerLook("index.json", lookWith(presence));

    const IndexLoading loading = store.load();

    checkOutOfReach(loading, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK_FALSE(loading.refusal.has_value());
    CHECK(store.count(StoreCallKind::Open) == 0);
}

TEST_CASE("a list that is there and cannot be looked at is out of reach and not lost",
          "[addons][store]") {
    const std::string name = GENERATE("index.json", "index.json.new");
    CAPTURE(name);
    LoadedStore store("load-unlooked", [&](StoreFolderBuilder& builder) {
        builder.withoutIndex().package("packages", walk()).file(name, listOfWalk());
    });
    store.disk().answerLook(name,
                            {.presence = FilePresence::Unreadable, .length = 0, .refusal = kFinal});

    const IndexLoading loading = store.load();

    checkOutOfReach(loading, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK(loading.refusal == kFinal);
    CHECK(store.kinds() == Kinds{StoreCallKind::List});
}

TEST_CASE("a list that the system refuses is tried for eight seconds and is then unreadable",
          "[addons][store]") {
    const StoreCallKind kind = GENERATE(StoreCallKind::Open, StoreCallKind::Read);
    LoadedStore store("load-refused",
                      [](StoreFolderBuilder& builder) { builder.installed(walk()); });

    store.disk().refuse({.kind = kind, .name = "index.json"}, kHeld, kTriesInEightSeconds - 1);
    CHECK(store.load().standing == IndexStanding::Sound);
    CHECK(store.count(kind) == kTriesInEightSeconds);
    CHECK(store.clock().pauses() == Pauses(kTriesInEightSeconds - 1, 200ms));

    store.disk().refuse({.kind = kind, .name = "index.json"}, kHeld, kTriesInEightSeconds);
    const IndexLoading held = store.load();
    checkOutOfReach(held, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK(held.refusal == kHeld);
    CHECK(store.count(kind) == 2 * kTriesInEightSeconds);
    CHECK(store.clock().elapsed() == 16s);
}

TEST_CASE("a refusal that will not pass ends the reading at once", "[addons][store]") {
    const StoreCallKind kind = GENERATE(StoreCallKind::Open, StoreCallKind::Read);
    LoadedStore store("load-refused-finally",
                      [](StoreFolderBuilder& builder) { builder.installed(walk()); });

    store.disk().refuse({.kind = kind, .name = "index.json"}, kFinal);
    const IndexLoading refused = store.load();
    checkOutOfReach(refused, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK(refused.refusal == kFinal);

    store.disk().refuse({.kind = kind, .name = "index.json"}, kHeld);
    CHECK(store.load(RefusalPatience::FinalAtOnce).refusal == kHeld);
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a store whose root cannot be listed has an unreadable list", "[addons][store]") {
    LoadedStore store("load-root", [](StoreFolderBuilder& builder) { builder.installed(walk()); });
    store.disk().refuse({.kind = StoreCallKind::List, .name = "."}, kFinal);

    const IndexLoading loading = store.load();

    checkOutOfReach(loading, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK(loading.refusal == kFinal);
    CHECK(store.kinds() == Kinds{StoreCallKind::List});
}

TEST_CASE("a list that goes before it could be opened counts as absent", "[addons][store]") {
    LoadedStore store("load-went", [](StoreFolderBuilder& builder) {
        builder.installed(walk()).file("index.json.new", listOfWalk());
    });
    store.disk().refuse({.kind = StoreCallKind::Open, .name = "index.json"}, kHeld);
    store.clock().meetAtEachWait([&](std::chrono::milliseconds) {
        CHECK(std::filesystem::remove(store.root() / "index.json"));
    });

    const IndexLoading loading = store.chain().load();

    CHECK(loading.standing == IndexStanding::Sound);
    CHECK(loading.pending == PendingIndex::IsTheIndex);
}

TEST_CASE("a list that is being written is read again until it is whole", "[addons][store]") {
    const std::string half = GENERATE(std::string(), listOfWalk().substr(0, 40));
    LoadedStore store("load-rewritten", [&](StoreFolderBuilder& builder) {
        builder.package("packages", walk()).file("index.json", half);
    });
    store.clock().meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        store.write("index.json", elapsed < 400ms ? listOfWalk().substr(0, 80) : listOfWalk());
    });

    const IndexLoading loading = store.chain().load();

    CHECK(loading.standing == IndexStanding::Sound);
    CHECK(loading.text == listOfWalk());
    CHECK(store.count(StoreCallKind::Read) == 3);
    CHECK(store.clock().pauses() == Pauses(2, 200ms));
}

TEST_CASE("a list that does not parse after five more readings is damaged", "[addons][store]") {
    const std::string text = GENERATE(std::string(), std::string("{\"schema\":1,"));
    LoadedStore store("load-damaged", [&](StoreFolderBuilder& builder) {
        builder.package("packages", walk()).file("index.json", text);
    });

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Damaged);
    CHECK(loading.text == text);
    CHECK_FALSE(loading.code().has_value());
    CHECK(store.count(StoreCallKind::Open) == 6);
    CHECK(store.clock().pauses() == Pauses(5, 200ms));
}

TEST_CASE("a list that parses and breaks a rule is damaged at the first reading",
          "[addons][store]") {
    const std::string text =
        GENERATE(std::string("[]"), std::string(R"({"schema":0,"minGame":[1,1,3],"packages":[]})"),
                 std::string(StoreLimits::kDeepestIndexJson + 1, '['));
    CAPTURE(text);
    LoadedStore store("load-against-a-rule",
                      [&](StoreFolderBuilder& builder) { builder.file("index.json", text); });

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Damaged);
    CHECK(loading.text == text);
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("of a list that is too long one byte past the limit is read", "[addons][store]") {
    LoadedStore store("load-too-long", [](StoreFolderBuilder& builder) {
        builder.file("index.json", std::string(StoreLimits::kMostIndexBytes + 1'000, ' '));
    });

    const IndexLoading loading = store.load();

    CHECK(loading.standing == IndexStanding::Damaged);
    CHECK(loading.reading.damage == IndexDamage::Length);
    CHECK(loading.text.size() == StoreLimits::kMostIndexBytes + 1);
    CHECK(store.count(StoreCallKind::Read) == 1);
}

TEST_CASE("a reading that is told to stop does not call the list damaged", "[addons][store]") {
    LoadedStore store("load-stopped", [](StoreFolderBuilder& builder) {
        builder.package("packages", walk()).file("index.json", "{");
    });
    store.clock().stop();

    const IndexLoading loading = store.load();

    checkOutOfReach(loading, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK(store.count(StoreCallKind::Read) == 1);
}

TEST_CASE("a list for which the memory runs out is unreadable and not damaged", "[addons][store]") {
    LoadedStore store("load-memory",
                      [](StoreFolderBuilder& builder) { builder.installed(walk()); });
    store.disk().refuse({.kind = StoreCallKind::Open, .name = "index.json"}, kHeld);
    store.clock().meetAtEachWait([](std::chrono::milliseconds) { throw std::bad_alloc(); });

    const IndexLoading loading = store.load();

    checkOutOfReach(loading, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK_FALSE(loading.refusal.has_value());
}

TEST_CASE(
    "a name that differs only in case is not the list, and it keeps the name where it takes it",
    "[addons][store]") {
    LoadedStore store("load-case", [](StoreFolderBuilder& builder) {
        builder.withoutIndex()
            .file("INDEX.JSON", listOfWalk())
            .file("Index.Json.New", listOfWalk());
    });
    const bool isBlindToCase =
        FilePresenceAdapter::look(store.root() / "index.json").presence == FilePresence::File;
    const IndexLoading here = store.load();
    CHECK(here.standing == (isBlindToCase ? IndexStanding::NameTaken : IndexStanding::Empty));
    CHECK(here.pending == (isBlindToCase ? PendingIndex::LeftAlone : PendingIndex::None));

    store.disk().answerLook("index.json", lookWith(FilePresence::File));
    checkOutOfReach(store.load(), IndexStanding::NameTaken, AddonCode::StoreNameTaken);

    LoadedStore free("load-case-free", [](StoreFolderBuilder& builder) {
        builder.withoutIndex().file("INDEX.JSON", listOfWalk());
    });
    free.disk().answerLook("index.json", lookWith(FilePresence::Absent));
    CHECK(free.load().standing == IndexStanding::Empty);
    CHECK(store.count(StoreCallKind::Open) + free.count(StoreCallKind::Open) == 0);
}

TEST_CASE("a whole list that waits is not taken up while another case of the name is in its way",
          "[addons][store]") {
    LoadedStore store("load-case-pending", [](StoreFolderBuilder& builder) {
        builder.withoutIndex()
            .file("INDEX.JSON", listOfWalk())
            .file("index.json.new", listOfWalk());
    });
    store.disk().answerLook("index.json", lookWith(FilePresence::File));

    checkOutOfReach(store.load(), IndexStanding::NameTaken, AddonCode::StoreNameTaken);
    CHECK(store.count(StoreCallKind::Open) == 0);
}

TEST_CASE("a list that another program holds is read when that program lets go",
          "[addons][store]") {
#ifndef _WIN32
    if (geteuid() == 0) {
        SKIP("nothing is held back from root");
    }
#endif
    LoadedStore store("load-held", [](StoreFolderBuilder& builder) { builder.installed(walk()); });
    auto holder = std::make_unique<test::ReadDenied>(store.root() / "index.json");
    store.clock().meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        if (elapsed >= 3s) {
            holder.reset();
        }
    });
    const IndexLoading let = store.chain().load();
    CHECK(let.standing == IndexStanding::Sound);
    CHECK(let.text == listOfWalk());
    CHECK(store.clock().elapsed() == 3s);

    const test::ReadDenied keeper(store.root() / "index.json");
    const IndexLoading kept = store.chain().load();
    checkOutOfReach(kept, IndexStanding::Unreadable, AddonCode::StoreIndexUnreadable);
    CHECK(kept.refusal.has_value());
    CHECK(store.clock().elapsed() == 11s);
}

#ifdef _WIN32
TEST_CASE("a list with the mark of a file kept elsewhere is told as not on this device",
          "[addons][store]") {
    LoadedStore store("load-offline",
                      [](StoreFolderBuilder& builder) { builder.installed(walk()); });
    const std::filesystem::path index = store.root() / "index.json";
    REQUIRE(SetFileAttributesW(index.c_str(), FILE_ATTRIBUTE_OFFLINE) != FALSE);

    const IndexLoading loading = store.chain().load();

    checkOutOfReach(loading, IndexStanding::NotLocal, AddonCode::StoreIndexNotLocal);
    CHECK(store.kinds() == Kinds{StoreCallKind::List});
}
#endif
