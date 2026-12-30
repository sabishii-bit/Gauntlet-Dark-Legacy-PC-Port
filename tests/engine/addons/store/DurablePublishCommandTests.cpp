#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using namespace std::chrono_literals;
using namespace std::string_view_literals;
using test::FolderSnapshot;
using test::FolderSnapshotBuilder;
using test::RecordingFileSystemProxy;
using test::StoreCall;
using test::StoreCallKind;

namespace {

using Kinds = std::vector<StoreCallKind>;

constexpr std::string_view kOld = "old";
constexpr std::string_view kNew = "new";
constexpr usize kTriesToTheEnd = 41;

constexpr SystemRefusal refusalOf(RefusalMeaning meaning) {
    return {.number = std::ranges::find(kRefusalNumbers, meaning, &RefusalNumber::meaning)->number};
}

constexpr SystemRefusal kDenied = refusalOf(RefusalMeaning::Denied);
constexpr SystemRefusal kFull = refusalOf(RefusalMeaning::Full);

PublishRefusal unwritableAt(PublishStep step, std::optional<SystemRefusal> refusal = std::nullopt) {
    return {.code = AddonCode::StoreUnwritable, .step = step, .refusal = refusal};
}

PublishRefusal takenAt(PublishStep step) {
    return {.code = AddonCode::StoreNameTaken, .step = step};
}

class PublishingStore {
public:
    explicit PublishingStore(std::string_view name)
        : m_scratch(name), m_disk(m_platform, m_scratch.path() / "store"),
          m_folder(m_disk, m_scratch.path() / "store") {
        m_scratch.folder("store");
    }

    PublishingStore& file(std::string_view name, std::string_view text) {
        m_scratch.file("store/" + std::string(name), text);
        return *this;
    }

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    test::StoreClockProxy& clock() { return m_clock; }
    std::filesystem::path root() const { return m_folder.root(); }

    std::optional<PublishRefusal> publish(std::string_view text,
                                          PublishedFile file = PublishedFile::CurrentIndex) {
        const RefusalRetryStrategy retries(m_clock, RefusalPatience::TriesAgain);
        return DurablePublishCommand(m_folder, retries, file).execute(text);
    }

    std::string textOf(std::string_view name) const { return readTextFile(root() / name); }
    FolderSnapshot picture() const { return FolderSnapshotBuilder::build(root()); }

    std::vector<std::string> names() const {
        std::vector<std::string> names;
        for (const test::SnapshotEntry& entry : picture().entries) {
            names.push_back(entry.name.generic_string());
        }
        return names;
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
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_folder;
    test::StoreClockProxy m_clock;
};

using Names = std::vector<std::string>;

} // namespace

TEST_CASE("bytes are flushed to the device before they take their name, and arrive unchanged",
          "[addons][store]") {
    constexpr std::string_view kText = "a\nb\r\nc\x1A"
                                       "d\0e\r"sv;
    PublishingStore store("durable-publish");
    store.file("index.json", kOld);
    store.disk().flushForReal();
    CHECK(store.publish(kText) == std::nullopt);
    CHECK(store.textOf("index.json") == kText);
    CHECK(store.names() == Names{"index.json"});
    CHECK(store.kinds() == Kinds{StoreCallKind::List, StoreCallKind::Create, StoreCallKind::Write,
                                 StoreCallKind::Flush, StoreCallKind::Close, StoreCallKind::Replace,
                                 StoreCallKind::FlushFolder});
    CHECK(store.disk().calls().back().name == ".");

    CHECK(store.publish("") == std::nullopt);
    CHECK(store.textOf("index.json").empty());
}

TEST_CASE("a file that is not there yet is published under its free name", "[addons][store]") {
    PublishingStore store("durable-publish");
    CHECK(store.publish(kNew) == std::nullopt);
    CHECK(store.textOf("index.json") == kNew);
    CHECK(store.names() == Names{"index.json"});
}

TEST_CASE("the earlier list has two names of its own", "[addons][store]") {
    const bool isAnIndexPending = GENERATE(false, true);
    CAPTURE(isAnIndexPending);
    PublishingStore store("durable-publish");
    store.file("index.json", kOld)
        .file("index.json.previous", "older")
        .file("index.json.previous.new", "half");
    if (isAnIndexPending) {
        store.file("index.json.new", "left");
    }
    CHECK(store.publish(kNew, PublishedFile::EarlierIndex) == std::nullopt);
    CHECK(store.names() == (isAnIndexPending
                                ? Names{"index.json", "index.json.new", "index.json.previous"}
                                : Names{"index.json", "index.json.previous"}));
    CHECK(store.textOf("index.json") == kOld);
    CHECK(store.textOf("index.json.previous") == kNew);
    CHECK(store.count(StoreCallKind::Remove) == 1);
}

TEST_CASE("a damaged list is kept under its own name and waits under the name of the list",
          "[addons][store]") {
    PublishingStore store("durable-publish");
    store.file("index.json", kOld)
        .file("index.json.new", "left")
        .file("index.json.previous", "older")
        .file("index.json.damaged", "oldest");
    CHECK(store.publish(kNew, PublishedFile::DamagedIndex) == std::nullopt);
    CHECK(store.names() == Names{"index.json", "index.json.damaged", "index.json.previous"});
    CHECK(store.textOf("index.json") == kOld);
    CHECK(store.textOf("index.json.previous") == "older");
    CHECK(store.textOf("index.json.damaged") == kNew);
}

TEST_CASE("each refused step ends the publish, and the pending file goes with it",
          "[addons][store]") {
    struct RefusedStep {
        StoreCallKind kind = StoreCallKind::List;
        PublishStep step = PublishStep::ListRoot;
    };
    const auto [kind, step] =
        GENERATE(RefusedStep{.kind = StoreCallKind::List, .step = PublishStep::ListRoot},
                 RefusedStep{.kind = StoreCallKind::Remove, .step = PublishStep::ClearPending},
                 RefusedStep{.kind = StoreCallKind::Create, .step = PublishStep::CreatePending},
                 RefusedStep{.kind = StoreCallKind::Write, .step = PublishStep::Write},
                 RefusedStep{.kind = StoreCallKind::Flush, .step = PublishStep::Flush},
                 RefusedStep{.kind = StoreCallKind::Close, .step = PublishStep::Close},
                 RefusedStep{.kind = StoreCallKind::Replace, .step = PublishStep::Replace});
    CAPTURE(kind);
    PublishingStore store("durable-publish");
    store.file("index.json", kOld).file("index.json.new", "left").file("notes.txt", "mine");
    store.disk().refuse({.kind = kind}, kFull);
    CHECK(store.publish(kNew) == unwritableAt(step, kFull));
    CHECK(store.textOf("index.json") == kOld);
    const bool isLeft = step == PublishStep::ListRoot || step == PublishStep::ClearPending;
    CHECK(store.names() == (isLeft ? Names{"index.json", "index.json.new", "notes.txt"}
                                   : Names{"index.json", "notes.txt"}));
    CHECK(store.count(StoreCallKind::Flush) <= 1);
    CHECK(store.clock().pauses().empty());
    CHECK(store.publish(kNew) == std::nullopt);
    CHECK(store.textOf("index.json") == kNew);
    CHECK(store.names() == Names{"index.json", "notes.txt"});
}

TEST_CASE("a write that was refused is not flushed", "[addons][store]") {
    PublishingStore store("durable-publish");
    store.disk().refuse({.kind = StoreCallKind::Write}, kFull);
    CHECK(store.publish(kNew) == unwritableAt(PublishStep::Write, kFull));
    CHECK(store.count(StoreCallKind::Flush) == 0);
    CHECK(store.count(StoreCallKind::Close) == 1);
    CHECK(store.count(StoreCallKind::Replace) == 0);
}

TEST_CASE("a folder that cannot be flushed does not take the new list back", "[addons][store]") {
    PublishingStore store("durable-publish");
    store.file("index.json", kOld);
    store.disk().refuse({.kind = StoreCallKind::FlushFolder}, kDenied);
    CHECK(store.publish(kNew) == std::nullopt);
    CHECK(store.textOf("index.json") == kNew);
    CHECK(store.count(StoreCallKind::FlushFolder) == 1);
}

TEST_CASE("a name that is held for eight seconds is waited for and no longer", "[addons][store]") {
    const StoreCallKind kind =
        GENERATE(StoreCallKind::Remove, StoreCallKind::Create, StoreCallKind::Replace);
    CAPTURE(kind);
    PublishingStore store("durable-publish");
    store.file("index.json", kOld).file("index.json.new", "left");
    store.disk().refuse({.kind = kind}, kDenied, kTriesToTheEnd - 1);
    CHECK(store.publish(kNew) == std::nullopt);
    CHECK(store.textOf("index.json") == kNew);
    CHECK(store.clock().elapsed() == 8s);

    store.file("index.json.new", "left");
    store.disk().refuse({.kind = kind}, kDenied, kTriesToTheEnd);
    CHECK(store.publish(kOld).value_or(PublishRefusal{}).refusal == kDenied);
    CHECK(store.textOf("index.json") == kNew);
    CHECK(store.clock().elapsed() == 16s);
}

TEST_CASE("the pending file is removed also when it is held for a moment", "[addons][store]") {
    PublishingStore store("durable-publish");
    store.file("index.json", kOld);
    store.disk()
        .refuse({.kind = StoreCallKind::Replace}, kFull)
        .refuse({.kind = StoreCallKind::Remove}, kDenied, 3);
    CHECK(store.publish(kNew) == unwritableAt(PublishStep::Replace, kFull));
    CHECK(store.names() == Names{"index.json"});
    CHECK(store.clock().elapsed() == 600ms);
}

TEST_CASE("a stop of the clock ends the waiting with the last refusal", "[addons][store]") {
    PublishingStore store("durable-publish");
    store.file("index.json", kOld);
    store.disk().refuse({.kind = StoreCallKind::Replace}, kDenied, kTriesToTheEnd);
    store.clock().meetAtEachWait([&](std::chrono::milliseconds) { store.clock().stop(); });
    CHECK(store.publish(kNew) == unwritableAt(PublishStep::Replace, kDenied));
    CHECK(store.count(StoreCallKind::Replace) == 1);
    CHECK(store.names() == Names{"index.json"});
}

TEST_CASE("a folder under the pending name is left alone", "[addons][store]") {
    PublishingStore store("durable-publish");
    store.file("index.json", kOld);
    store.scratch().folder("store/index.json.new");
    const FolderSnapshot before = store.picture();
    CHECK(store.publish(kNew) == unwritableAt(PublishStep::ClearPending));
    CHECK(store.picture() == before);
    CHECK(store.kinds() == Kinds{StoreCallKind::List});
}

TEST_CASE("a link under the pending name is removed and never written through", "[addons][store]") {
    PublishingStore store("durable-publish");
    store.file("index.json", kOld);
    store.scratch().file("outside/marker", "mine");
    REQUIRE(store.scratch().linkedFolder("store/index.json.new", store.root() / "../outside"));
    CHECK(store.publish(kNew) == std::nullopt);
    CHECK(store.names() == Names{"index.json"});
    CHECK(store.textOf("index.json") == kNew);
    CHECK(readTextFile(store.scratch().path() / "outside" / "marker") == "mine");
}

TEST_CASE("a folder or a link under the published name is left alone", "[addons][store]") {
    enum class Foreign : u8 { Folder, LinkToFolder, LinkToFile };
    const PublishedFile published =
        GENERATE(PublishedFile::CurrentIndex, PublishedFile::EarlierIndex);
    const Foreign foreign = GENERATE(Foreign::Folder, Foreign::LinkToFolder, Foreign::LinkToFile);
    CAPTURE(published, foreign);
    const std::string name =
        published == PublishedFile::CurrentIndex ? "index.json" : "index.json.previous";
    PublishingStore store("durable-publish");
    store.file(name + ".new", "left");
    store.scratch().file("outside/marker", "mine");
    const std::filesystem::path outside = store.scratch().path() / "outside";
    switch (foreign) {
    case Foreign::Folder: store.file(name + "/marker", "mine"); break;
    case Foreign::LinkToFolder:
        REQUIRE(store.scratch().linkedFolder("store/" + name, outside));
        break;
    case Foreign::LinkToFile:
        if (!store.scratch().symbolicLink("store/" + name, outside / "marker")) {
            SKIP("this user may not make symbolic links");
        }
        break;
    }
    const FolderSnapshot before = store.picture();
    CHECK(store.publish(kNew, published) == unwritableAt(PublishStep::LookAtName));
    CHECK(store.picture() == before);
    CHECK(readTextFile(outside / "marker") == "mine");
    CHECK(store.kinds() == Kinds{StoreCallKind::List});
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a listed name that cannot be looked at is not written over", "[addons][store]") {
    PublishingStore store("durable-publish");
    store.file("index.json", kOld);
    store.disk().answerLook(
        "index.json", {.presence = FilePresence::Unreadable, .length = 0, .refusal = kDenied});
    CHECK(store.publish(kNew) == unwritableAt(PublishStep::LookAtName, kDenied));
    CHECK(store.textOf("index.json") == kOld);
    CHECK(store.kinds() == Kinds{StoreCallKind::List});
}

TEST_CASE("a listed file that is not on this device or has just gone does not stop a publish",
          "[addons][store]") {
    const FilePresence presence = GENERATE(FilePresence::NotLocal, FilePresence::Absent);
    CAPTURE(presence);
    PublishingStore store("durable-publish");
    store.file("index.json", kOld);
    store.disk().answerLook("index.json",
                            {.presence = presence, .length = 0, .refusal = std::nullopt});
    CHECK(store.publish(kNew) == std::nullopt);
    CHECK(store.textOf("index.json") == kNew);
}

TEST_CASE("a root that is not there or is no folder is not made", "[addons][store]") {
    PublishingStore store("durable-publish");
    std::filesystem::remove(store.root());
    const std::optional<PublishRefusal> absent = store.publish(kNew);
    CHECK(absent.value_or(PublishRefusal{}).step == PublishStep::ListRoot);
    CHECK(absent.value_or(PublishRefusal{}).code == AddonCode::StoreUnwritable);
    CHECK_FALSE(std::filesystem::exists(store.root()));
    CHECK(store.kinds() == Kinds{StoreCallKind::List});
}

TEST_CASE("a file whose name differs only in the case of a letter is never written over",
          "[addons][store]") {
    struct ForeignFile {
        std::string name;
        PublishedFile published = PublishedFile::CurrentIndex;
        PublishStep step = PublishStep::LookAtName;
    };
    const auto [foreign, published, step] = GENERATE(
        ForeignFile{.name = "INDEX.JSON"},
        ForeignFile{.name = "INDEX.JSON.NEW", .step = PublishStep::CreatePending},
        ForeignFile{.name = "INDEX.JSON.PREVIOUS", .published = PublishedFile::EarlierIndex},
        ForeignFile{.name = "INDEX.JSON.PREVIOUS.NEW",
                    .published = PublishedFile::EarlierIndex,
                    .step = PublishStep::CreatePending});
    CAPTURE(foreign);
    PublishingStore store("durable-publish");
    store.file(foreign, "mine");
    if (published == PublishedFile::EarlierIndex) {
        store.file("index.json", kOld);
    }
    const FolderSnapshot before = store.picture();
    const std::optional<PublishRefusal> refusal = store.publish(kNew, published);
    CHECK(store.textOf(foreign) == "mine");
#ifdef _WIN32
    CHECK(refusal == takenAt(step));
    CHECK(store.picture() == before);
#else
    CHECK(refusal == std::nullopt);
    CHECK(store.picture() != before);
    CHECK(store.textOf(published == PublishedFile::CurrentIndex ? "index.json"
                                                                : "index.json.previous") == kNew);
#endif
}

TEST_CASE("a name that is found but not listed is somebody else's", "[addons][store]") {
    PublishingStore store("durable-publish");
    store.disk().answerLook("index.json",
                            {.presence = FilePresence::File, .length = 0, .refusal = std::nullopt});
    CHECK(store.publish(kNew) == takenAt(PublishStep::LookAtName));
    CHECK(store.names().empty());
    CHECK(store.kinds() == Kinds{StoreCallKind::List, StoreCallKind::Look});
}

TEST_CASE("a name that cannot be looked at is not written over", "[addons][store]") {
    const FilePresence presence = GENERATE(FilePresence::Unreadable, FilePresence::FolderAbsent);
    PublishingStore store("durable-publish");
    store.disk().answerLook("index.json", {.presence = presence, .length = 0, .refusal = kDenied});
    CHECK(store.publish(kNew) == unwritableAt(PublishStep::LookAtName, kDenied));
    CHECK(store.names().empty());
}
