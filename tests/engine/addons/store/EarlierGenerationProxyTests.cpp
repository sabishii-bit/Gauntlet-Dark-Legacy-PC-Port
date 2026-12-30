#include <algorithm>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EarlierGenerationProxy.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IndexPublishCommand.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "LogCapture.h"

using namespace gdl;
using test::FolderSnapshot;
using test::FolderSnapshotBuilder;
using test::ListAfterwards;
using test::PlannedCall;
using test::RecordingFileSystemProxy;
using test::SampleEntry;
using test::SamplePackage;
using test::StepReport;
using test::StoreActEnd;
using test::StoreActPlan;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::StoreStage;
using test::StoreStepIterator;

namespace {

using Edit = std::function<void(SampleEntry&)>;
using Ids = std::vector<std::string>;

constexpr VersionNumbers kGame{1, 2, 0};
constexpr usize kTriesToTheEnd = 41;
constexpr std::string_view kEarlier = "index.json.previous";
constexpr std::string_view kPendingEarlier = "index.json.previous.new";

constexpr SystemRefusal kDenied{
    .number = std::ranges::find(kRefusalNumbers, RefusalMeaning::Denied, &RefusalNumber::meaning)
                  ->number};
constexpr SystemRefusal kFull{
    .number =
        std::ranges::find(kRefusalNumbers, RefusalMeaning::Full, &RefusalNumber::meaning)->number};

const std::vector<test::StepComplaint> kNoComplaints;

const SamplePackage& walk() {
    static const SamplePackage kPackage = SamplePackage::of("walk");
    return kPackage;
}

const SamplePackage& laterWalk() {
    static const SamplePackage kPackage = SamplePackage::of("walk", 7);
    return kPackage;
}

const SamplePackage& lamp() {
    static const SamplePackage kPackage = SamplePackage::of("lamp");
    return kPackage;
}

SampleEntry entryOf(const SamplePackage& package, const Edit& edit = {}) {
    SampleEntry entry(package);
    if (edit) {
        edit(entry);
    }
    return entry;
}

void switchOn(SampleEntry& entry) {
    entry.enabled = true;
}

void markRemoved(SampleEntry& entry) {
    entry.removing = true;
}

void settle(SampleEntry& entry) {
    entry.enabled = true;
    entry.settings = {{.name = "pace", .json = "3"}};
    entry.carried = {{.name = "later", .json = "[1,2]"}};
}

std::string textOf(const std::vector<SampleEntry>& entries) {
    return StoreFolderBuilder::indexText(entries);
}

StoreIndexMemento listIn(const std::string& text) {
    const IndexReading reading = StoreIndexReadBuilder::build(text, kGame, StoreLimits::kLatestDay);
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    REQUIRE(reading.dropped == 0);
    return reading.index;
}

StoredPackageName nameOf(const SamplePackage& package) {
    return StoredNameAdapter::packageNameFrom(package.fileName()).value();
}

OpenedIndex readWhole(std::string_view text) {
    return {.text = text, .verdict = IndexVerdict::Sound};
}

PublishRefusal unwritableAt(PublishStep step, std::optional<SystemRefusal> refusal = std::nullopt) {
    return {.code = AddonCode::StoreUnwritable, .step = step, .refusal = refusal};
}

std::optional<PublishRefusal> takeOut(const EarlierGenerationProxy& earlier, bool isRemoval,
                                      const SamplePackage& package) {
    return isRemoval ? earlier.strike(nameOf(package)) : earlier.switchOff(nameOf(package));
}

class EarlierStore {
public:
    EarlierStore()
        : m_disk(m_platform, m_scratch.path() / "store"),
          m_folder(m_disk, m_scratch.path() / "store") {
        StoreFolderBuilder(root())
            .entry(entryOf(walk(), switchOn))
            .package("packages", walk())
            .file("notes.txt", "mine")
            .build();
        m_lock = StoreLockProxy::take(m_folder, m_clock, {}).lock;
        REQUIRE(m_lock != nullptr);
        m_callsBefore = m_disk.calls().size();
    }

    EarlierStore& file(std::string_view name, std::string_view text) {
        m_scratch.file("store/" + std::string(name), text);
        return *this;
    }
    EarlierStore& earlier(const std::vector<SampleEntry>& entries) {
        return file(kEarlier, textOf(entries));
    }

    EarlierGenerationProxy proxy() const {
        return {m_folder, RefusalRetryStrategy(m_clock, RefusalPatience::TriesAgain), *m_lock,
                kGame};
    }

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    std::filesystem::path root() const { return m_folder.root(); }
    std::string earlierText() const { return readTextFile(root() / kEarlier); }
    bool hasEarlier() const { return std::filesystem::exists(root() / kEarlier); }
    FolderSnapshot picture() const { return FolderSnapshotBuilder::build(root()); }

    usize count(StoreCallKind kind) const {
        return static_cast<usize>(std::ranges::count(m_disk.calls(), kind, &StoreCall::kind));
    }
    bool hasOnlyLooked() const {
        return std::ranges::all_of(
            m_disk.calls().begin() + static_cast<std::ptrdiff_t>(m_callsBefore),
            m_disk.calls().end(), [](const StoreCall& call) {
                return call.kind == StoreCallKind::List || call.kind == StoreCallKind::Open ||
                       call.kind == StoreCallKind::Read;
            });
    }

private:
    test::HostileFolderBuilder m_scratch{"earlier-list"};
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_folder;
    mutable test::StoreClockProxy m_clock;
    std::unique_ptr<const HeldStoreLock> m_lock;
    usize m_callsBefore = 0;
};

Ids idsOf(const std::vector<StoreEntry>& entries) {
    Ids ids;
    for (const StoreEntry& entry : entries) {
        ids.push_back(
            StoredNameAdapter::textOf(StoredNameAdapter::packageName(entry.addon, entry.id)));
    }
    return ids;
}

} // namespace

TEST_CASE("the earlier list gives back each entry it proves, and no removed one",
          "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk(), settle), entryOf(lamp(), markRemoved), entryOf(laterWalk())});
    const std::vector<StoreEntry> entries =
        store.proxy().provenEntries(StoreLimits::kLatestDay).value();
    CHECK(entries == listIn(textOf({entryOf(walk(), settle), entryOf(laterWalk())})).entries);
    CHECK(store.hasOnlyLooked());
}

TEST_CASE("a day of the earlier list that lies ahead becomes today", "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk())});
    const std::vector<StoreEntry> entries =
        store.proxy().provenEntries(test::kSampleDay - 1).value();
    REQUIRE(entries.size() == 1);
    CHECK(entries.front().addedDay == test::kSampleDay - 1);
    CHECK(entries.front().usedDay == test::kSampleDay - 1);
}

TEST_CASE("a broken entry of the earlier list is lost alone", "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk(), [](SampleEntry& entry) { entry.state = "kept"; }),
                   entryOf(lamp(), switchOn)});
    CHECK(idsOf(store.proxy().provenEntries(StoreLimits::kLatestDay).value()) ==
          Ids{lamp().fileName()});
}

TEST_CASE("an earlier list that no game would trust proves nothing and is left alone",
          "[addons][store]") {
    const std::string sound = textOf({entryOf(walk(), switchOn)});
    std::string newer = sound;
    newer.replace(newer.find("\"schema\": 1"), 11, "\"schema\": 2");
    std::string tooLong = sound;
    tooLong.resize(StoreLimits::kMostIndexBytes + 1, ' ');
    const std::string text = GENERATE_COPY(newer, tooLong, sound.substr(0, sound.size() / 2),
                                           std::string(), std::string("[]"));
    CAPTURE(text.size());
    EarlierStore store;
    store.file(kEarlier, text);
    CHECK(store.proxy().provenEntries(StoreLimits::kLatestDay) == std::vector<StoreEntry>{});
    CHECK(store.proxy().strike(nameOf(walk())) == std::nullopt);
    CHECK(store.proxy().switchOff(nameOf(walk())) == std::nullopt);
    CHECK(store.earlierText() == text);
    CHECK(store.hasOnlyLooked());
}

TEST_CASE("an earlier list of the greatest length is read, and a longer one is not",
          "[addons][store]") {
    const usize tooMany = GENERATE(usize{0}, usize{1});
    std::string text = textOf({entryOf(walk(), switchOn)});
    text.resize(StoreLimits::kMostIndexBytes + tooMany, ' ');
    EarlierStore store;
    store.file(kEarlier, text);
    CHECK(store.proxy().provenEntries(StoreLimits::kLatestDay).value().size() == 1 - tooMany);
    CHECK(store.count(StoreCallKind::Read) == 1 - tooMany);
}

TEST_CASE("an earlier list that cannot be read now is not taken for an absent one",
          "[addons][store]") {
    EarlierStore store;
    CHECK(store.proxy().provenEntries(StoreLimits::kLatestDay) == std::vector<StoreEntry>{});
    store.earlier({entryOf(walk(), switchOn)});
    SECTION("the folder cannot be listed") {
        store.disk().refuse({.kind = StoreCallKind::List}, kDenied);
    }
    SECTION("the file is held to the end") {
        store.disk().refuse({.kind = StoreCallKind::Open}, kDenied, kTriesToTheEnd);
    }
    SECTION("its bytes are refused") {
        store.disk().refuse({.kind = StoreCallKind::Read}, kDenied, kTriesToTheEnd);
    }
    SECTION("its bytes are not on this device") {
        store.disk().answerLook(kEarlier,
                                {.presence = FilePresence::NotLocal, .length = 0, .refusal = {}});
    }
    CHECK(store.proxy().provenEntries(StoreLimits::kLatestDay) == std::nullopt);
    CHECK(store.hasOnlyLooked());
}

TEST_CASE("a placeholder of the earlier list is never opened", "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn)});
    store.disk().answerLook(kEarlier,
                            {.presence = FilePresence::NotLocal, .length = 0, .refusal = {}});
    CHECK(store.proxy().provenEntries(StoreLimits::kLatestDay) == std::nullopt);
    CHECK(store.proxy().switchOff(nameOf(walk())) == std::nullopt);
    CHECK(store.count(StoreCallKind::Open) == 0);
    CHECK_FALSE(store.hasEarlier());
}

TEST_CASE("an earlier list that is held for a moment is waited for", "[addons][store]") {
    const StoreCallKind held = GENERATE(StoreCallKind::Open, StoreCallKind::Read);
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn)});
    store.disk().refuse({.kind = held}, kDenied, kTriesToTheEnd - 1);
    const auto entries = store.proxy().provenEntries(StoreLimits::kLatestDay);
    REQUIRE(entries.has_value());
    CHECK(idsOf(*entries) == Ids{walk().fileName()});
    CHECK(store.count(held) == kTriesToTheEnd);
}

TEST_CASE("what is no plain file at the name of the earlier list proves nothing and stays",
          "[addons][store]") {
    EarlierStore store;
    store.scratch().file("outside/marker", "mine");
    if (GENERATE(false, true)) {
        store.scratch().folder("store/index.json.previous");
    } else {
        REQUIRE(
            store.scratch().linkedFolder("store/index.json.previous", store.root() / "../outside"));
    }
    const FolderSnapshot before = store.picture();
    CHECK(store.proxy().provenEntries(StoreLimits::kLatestDay) == std::vector<StoreEntry>{});
    CHECK(store.proxy().strike(nameOf(walk())) == std::nullopt);
    CHECK(store.picture() == before);
    CHECK(store.count(StoreCallKind::Open) == 0);
    CHECK(readTextFile(store.scratch().path() / "outside" / "marker") == "mine");
}

TEST_CASE("an opening that needed no help keeps the bytes that it read", "[addons][store]") {
    const std::string text = " " + textOf({entryOf(walk(), settle), entryOf(lamp(), markRemoved)});
    EarlierStore store;
    if (GENERATE(false, true)) {
        store.file(kEarlier, GENERATE(as<std::string>(), "half a li", ""));
    }
    store.proxy().keep(readWhole(text));
    CHECK(store.earlierText() == text);
    CHECK_FALSE(std::filesystem::exists(store.root() / kPendingEarlier));
}

TEST_CASE("the same bytes are not written a second time", "[addons][store]") {
    const std::string text = textOf({entryOf(walk(), switchOn)});
    EarlierStore store;
    store.file(kEarlier, text);
    store.proxy().keep(readWhole(text));
    CHECK(store.count(StoreCallKind::Read) == 1);
    CHECK(store.hasOnlyLooked());
}

TEST_CASE("an opening that needed help leaves the earlier list as it is", "[addons][store]") {
    const std::string text = textOf({entryOf(lamp())});
    OpenedIndex opened = readWhole(text);
    SECTION("no verdict") {
        opened = {.text = text};
    }
    SECTION("a damaged list") {
        opened.verdict = IndexVerdict::Damaged;
    }
    SECTION("a newer list") {
        opened.verdict = IndexVerdict::Newer;
    }
    SECTION("a dropped entry") {
        opened.dropped = 1;
    }
    SECTION("a restored entry") {
        opened.restored = 1;
    }
    SECTION("an adopted file") {
        opened.adopted = 1;
    }
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn)});
    const FolderSnapshot before = store.picture();
    store.proxy().keep(opened);
    CHECK(store.picture() == before);
    CHECK(store.hasOnlyLooked());
}

TEST_CASE("an earlier list that cannot be renewed stays, and the log says so", "[addons][store]") {
    const std::string text = textOf({entryOf(lamp())});
    EarlierStore store;
    store.earlier({entryOf(walk())});
    const FolderSnapshot before = store.picture();
    std::string expected;
    SECTION("the disk is full") {
        store.disk().refuse({.kind = StoreCallKind::Write}, kFull);
        expected = std::format("(store.unwritable, {})", kFull.number);
    }
    SECTION("the lock file is another one") {
        store.disk().refuse({.kind = StoreCallKind::CompareLock}, kFull);
        expected = "(store.lock-moved, 0)";
    }
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { store.proxy().keep(readWhole(text)); });
    CHECK(store.picture() == before);
    CHECK(warnings ==
          std::vector{"The earlier list of add-ons could not be renewed " + expected + "."});
}

TEST_CASE("a removed package is struck from the earlier list and the others stay as they are",
          "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk(), settle), entryOf(lamp(), settle), entryOf(laterWalk())});
    const StoredPackageName removed =
        nameOf(GENERATE(as<bool>(), false, true) ? walk() : laterWalk());
    const bool isTheFirst = removed == nameOf(walk());
    CHECK(store.proxy().strike(removed) == std::nullopt);
    CHECK(listIn(store.earlierText()) ==
          listIn(isTheFirst ? textOf({entryOf(lamp(), settle), entryOf(laterWalk())})
                            : textOf({entryOf(walk(), settle), entryOf(lamp(), settle)})));
}

TEST_CASE("a package that was switched off is off in the earlier list and keeps the rest",
          "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk(), settle), entryOf(lamp(), settle), entryOf(laterWalk())});
    CHECK(store.proxy().switchOff(nameOf(walk())) == std::nullopt);
    StoreIndexMemento expected =
        listIn(textOf({entryOf(walk(), settle), entryOf(lamp(), settle), entryOf(laterWalk())}));
    expected.entries.front().enabled = false;
    CHECK(listIn(store.earlierText()) == expected);
}

TEST_CASE("nothing is written when the earlier list has nothing to give back", "[addons][store]") {
    EarlierStore store;
    SECTION("no earlier list") {}
    SECTION("no such entry") {
        store.earlier({entryOf(lamp(), switchOn), entryOf(laterWalk(), switchOn)});
        CHECK(store.proxy().strike(nameOf(walk())) == std::nullopt);
    }
    SECTION("an entry that is off already") {
        store.earlier({entryOf(walk()), entryOf(laterWalk(), switchOn)});
    }
    const FolderSnapshot before = store.picture();
    CHECK(store.proxy().switchOff(nameOf(walk())) == std::nullopt);
    CHECK(store.picture() == before);
    CHECK(store.hasOnlyLooked());
}

TEST_CASE("an earlier list that is held for a moment is changed and stays", "[addons][store]") {
    const StoreCallKind held = GENERATE(StoreCallKind::Open, StoreCallKind::Read);
    const bool isRemoval = GENERATE(false, true);
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn), entryOf(lamp(), settle)});
    store.disk().refuse({.kind = held}, kDenied, kTriesToTheEnd - 1);
    CHECK(takeOut(store.proxy(), isRemoval, walk()) == std::nullopt);
    REQUIRE(store.hasEarlier());
    const std::vector left = isRemoval ? std::vector{entryOf(lamp(), settle)}
                                       : std::vector{entryOf(walk()), entryOf(lamp(), settle)};
    CHECK(listIn(store.earlierText()).entries == listIn(textOf(left)).entries);
    CHECK(store.count(held) == kTriesToTheEnd);
}

TEST_CASE("an earlier list that cannot be changed goes, and the act goes on", "[addons][store]") {
    const bool isRemoval = GENERATE(false, true);
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn), entryOf(lamp(), switchOn)});
    SECTION("it is held at its reading") {
        store.disk().refuse({.kind = StoreCallKind::Open}, kDenied, kTriesToTheEnd);
    }
    SECTION("its bytes are refused") {
        store.disk().refuse({.kind = StoreCallKind::Read}, kDenied, kTriesToTheEnd);
    }
    SECTION("the disk is full") {
        store.disk().refuse({.kind = StoreCallKind::Write}, kFull);
    }
    SECTION("its name is held") {
        store.disk().refuse({.kind = StoreCallKind::Replace}, kDenied, kTriesToTheEnd);
    }
    SECTION("its name is held at the deletion too, for a moment") {
        store.disk()
            .refuse({.kind = StoreCallKind::Write}, kFull)
            .refuse({.kind = StoreCallKind::Remove, .name = kEarlier}, kDenied, kTriesToTheEnd - 1);
    }
    std::optional<PublishRefusal> refusal;
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { refusal = takeOut(store.proxy(), isRemoval, walk()); });
    CHECK(refusal == std::nullopt);
    CHECK_FALSE(store.hasEarlier());
    CHECK_FALSE(std::filesystem::exists(store.root() / kPendingEarlier));
    CHECK(readTextFile(store.root() / "index.json") == textOf({entryOf(walk(), switchOn)}));
    CHECK(readTextFile(store.root() / "notes.txt") == "mine");
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().ends_with("and was removed."));
}

TEST_CASE("an earlier list that can neither be changed nor deleted ends the act",
          "[addons][store]") {
    const bool isRemoval = GENERATE(false, true);
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn)});
    store.disk().refuse({.kind = StoreCallKind::Remove, .name = kEarlier}, kDenied, kTriesToTheEnd);
    PublishRefusal expected;
    SECTION("the write is refused, and its number is the one that is told") {
        store.disk().refuse({.kind = StoreCallKind::Write}, kFull);
        expected = unwritableAt(PublishStep::Write, kFull);
    }
    SECTION("the reading is refused") {
        store.disk().refuse({.kind = StoreCallKind::Read}, kFull);
        expected = unwritableAt(PublishStep::LookAtName, kFull);
    }
    SECTION("the bytes are not on this device, so the deletion's number is told") {
        store.disk().answerLook(kEarlier,
                                {.presence = FilePresence::NotLocal, .length = 0, .refusal = {}});
        expected = unwritableAt(PublishStep::LookAtName, kDenied);
    }
    const FolderSnapshot before = store.picture();
    CHECK(takeOut(store.proxy(), isRemoval, walk()) == expected);
    CHECK(store.picture() == before);
}

TEST_CASE("a folder that cannot be listed ends the act before anything is touched",
          "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn)});
    const FolderSnapshot before = store.picture();
    SECTION("at the first look") {
        store.disk().refuse({.kind = StoreCallKind::List}, kDenied);
        CHECK(store.proxy().strike(nameOf(walk())) == unwritableAt(PublishStep::ListRoot, kDenied));
        CHECK(store.hasOnlyLooked());
    }
    SECTION("before the deletion") {
        store.disk()
            .refuse({.kind = StoreCallKind::Read}, kFull)
            .refuse({.kind = StoreCallKind::List, .nth = 2}, kDenied);
        CHECK(store.proxy().strike(nameOf(walk())) == unwritableAt(PublishStep::LookAtName, kFull));
        CHECK(store.count(StoreCallKind::Remove) == 0);
    }
    CHECK(store.picture() == before);
}

TEST_CASE("an earlier list is neither written nor deleted once the lock file is another one",
          "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn)});
    const FolderSnapshot before = store.picture();
    store.disk().refuse({.kind = StoreCallKind::CompareLock}, kFull);
    if (GENERATE(false, true)) {
        store.disk().refuse({.kind = StoreCallKind::Read}, kFull);
    }
    CHECK(store.proxy().switchOff(nameOf(walk())) ==
          PublishRefusal{.code = AddonCode::StoreLockMoved, .step = PublishStep::CompareLock});
    CHECK(store.picture() == before);
}

TEST_CASE("an earlier list that would grow too long by the change goes instead",
          "[addons][store]") {
    StoreIndexMemento index = listIn(textOf({entryOf(walk(), switchOn)}));
    std::string text = StoreIndexTextBuilder::build(index).value();
    std::erase(text, '\n');
    const usize end = text.rfind('}');
    const std::string_view key = R"(,"later":"")";
    text.insert(end, key);
    text.insert(end + key.size() - 1, StoreLimits::kMostIndexBytes - text.size(), 'x');
    REQUIRE(text.size() == StoreLimits::kMostIndexBytes);
    REQUIRE(listIn(text).entries == index.entries);
    EarlierStore store;
    store.file(kEarlier, text);
    CHECK(store.proxy().switchOff(nameOf(walk())) == std::nullopt);
    CHECK_FALSE(store.hasEarlier());
    CHECK(store.count(StoreCallKind::Create) == 0);
}

TEST_CASE("a file whose name differs from the earlier list's in the case of a letter stays",
          "[addons][store]") {
    const std::string text = textOf({entryOf(walk(), switchOn)});
    EarlierStore store;
    store.file("INDEX.JSON.PREVIOUS", text);
    const FolderSnapshot before = store.picture();
    CHECK(store.proxy().provenEntries(StoreLimits::kLatestDay) == std::vector<StoreEntry>{});
    CHECK(store.proxy().strike(nameOf(walk())) == std::nullopt);
    CHECK(store.picture() == before);
    CHECK(store.hasOnlyLooked());
    store.proxy().keep(readWhole(textOf({entryOf(lamp())})));
    CHECK(readTextFile(store.root() / "INDEX.JSON.PREVIOUS") == text);
}

TEST_CASE("a file that took the name in another case meanwhile is not deleted", "[addons][store]") {
    EarlierStore store;
    store.earlier({entryOf(walk(), switchOn)});
    store.disk().refuseWhile({.kind = StoreCallKind::Read}, kFull, [&, isDone = false]() mutable {
        if (!std::exchange(isDone, true)) {
            std::filesystem::rename(store.root() / kEarlier, store.root() / "INDEX.JSON.PREVIOUS");
        }
        return true;
    });
    CHECK(store.proxy().strike(nameOf(walk())) == std::nullopt);
    CHECK(readTextFile(store.root() / "INDEX.JSON.PREVIOUS") ==
          textOf({entryOf(walk(), switchOn)}));
    CHECK(store.count(StoreCallKind::Remove) == 0);
}

namespace {

StoreActEnd takeAway(const StoreStage& stage, bool isRemoval) {
    const StoreFolderFacade folder(stage.fileSystem, stage.root);
    const std::filesystem::path index = stage.root / "index.json";
    StoreIndexMemento published = listIn(readTextFile(index));
    const StoreLockTaking taking = StoreLockProxy::take(folder, stage.clock, {});
    if (taking.lock == nullptr) {
        return {.succeeds = false,
                .code = std::string(AddonCodeFlyweight::row(taking.code.value()).spelling)};
    }
    const RefusalRetryStrategy retries(stage.clock, RefusalPatience::TriesAgain);
    std::optional<PublishRefusal> refusal =
        takeOut(EarlierGenerationProxy(folder, retries, *taking.lock, kGame), isRemoval, walk());
    if (!refusal) {
        StoreIndexMemento wanted = published;
        wanted.entries.front().enabled = false;
        wanted.entries.front().removing = isRemoval;
        refusal = IndexPublishCommand(folder, retries, *taking.lock, kGame)
                      .execute(std::move(wanted), published);
    }
    return {.succeeds = !refusal.has_value(),
            .code = refusal ? std::string(AddonCodeFlyweight::row(refusal->code).spelling) : "",
            .indexInMemory = StoreIndexTextBuilder::build(published)};
}

void layTwoLists(const std::filesystem::path& root) {
    const std::vector entries{entryOf(walk(), settle), entryOf(lamp(), settle)};
    StoreFolderBuilder(root)
        .entry(entries.front())
        .entry(entries.back())
        .earlierEntry(entries.front())
        .earlierEntry(entries.back())
        .package("packages", walk())
        .package("packages", lamp())
        .file("notes.txt", "mine")
        .build();
}

std::vector<PlannedCall> callsOfTheAct() {
    const test::PlannedRefusalEnd goesOn{
        .code = "", .succeeds = true, .endsTheAct = false, .list = ListAfterwards::AsAfter};
    const auto written = [](const std::string& pending) {
        return std::vector<PlannedCall>{{.kind = StoreCallKind::List, .names = "."},
                                        {.kind = StoreCallKind::Create, .names = pending},
                                        {.kind = StoreCallKind::Write, .names = pending},
                                        {.kind = StoreCallKind::Flush, .names = pending},
                                        {.kind = StoreCallKind::Close, .names = pending}};
    };
    const PlannedCall comparison{.kind = StoreCallKind::CompareLock,
                                 .names = "lock",
                                 .refused = {.code = "store.lock-moved"}};
    std::vector<PlannedCall> earlier = written("index.json.previous.new");
    earlier.insert(
        earlier.begin(),
        {{.kind = StoreCallKind::Open, .names = "index.json.previous"},
         {.kind = StoreCallKind::Read, .names = "index.json.previous", .tries = kTriesToTheEnd}});
    earlier.push_back(
        {.kind = StoreCallKind::Replace, .names = "index.json.previous.new > index.json.previous"});
    earlier.push_back({.kind = StoreCallKind::FlushFolder, .names = "."});
    for (PlannedCall& call : earlier) {
        call.refused = goesOn;
    }
    earlier.insert(earlier.begin() + 2, comparison);

    std::vector<PlannedCall> calls{{.kind = StoreCallKind::TakeLock,
                                    .names = "lock",
                                    .refused = {.code = "store.busy"},
                                    .tries = StoreLimits::kLockTries},
                                   {.kind = StoreCallKind::List, .names = "."}};
    calls.insert(calls.end(), earlier.begin(), earlier.end());
    calls.push_back(comparison);
    const std::vector<PlannedCall> ofTheIndex = written("index.json.new");
    calls.insert(calls.end(), ofTheIndex.begin(), ofTheIndex.end());
    calls.push_back({.kind = StoreCallKind::Replace,
                     .names = "index.json.new > index.json",
                     .afterStop = ListAfterwards::AsAfter});
    calls.push_back({.kind = StoreCallKind::FlushFolder,
                     .names = ".",
                     .afterStop = ListAfterwards::AsAfter,
                     .refused = goesOn});
    return calls;
}

enum class CutShort : u8 { StopBefore, StopWithin, StopAfter, RefuseOnce, RefuseToTheEnd };

struct CutWay {
    CutShort way = CutShort::StopBefore;
    usize actsThatTook = 0;
};

struct CutOutcome {
    usize calls = 0;
    bool isOnInTheIndex = false;
    bool isOnInTheEarlierList = false;
    bool isInTheEarlierList = false;
    bool hasTheOther = false;
};

CutOutcome cutShort(bool isRemoval, CutShort way, usize call) {
    const test::HostileFolderBuilder scratch("earlier-list-steps");
    const std::filesystem::path root = scratch.path() / "store";
    layTwoLists(root);
    PlatformStoreFileSystemAdapter platform;
    test::StoreClockProxy clock;
    CutOutcome outcome;
    {
        RecordingFileSystemProxy disk(platform, root);
        switch (way) {
        case CutShort::StopBefore: disk.stopBefore({.nth = call}); break;
        case CutShort::StopWithin: disk.stopWithin({.nth = call}); break;
        case CutShort::StopAfter: disk.stopAfter({.nth = call}); break;
        case CutShort::RefuseOnce: disk.refuse({.nth = call}, kFull); break;
        case CutShort::RefuseToTheEnd: disk.refuse({.nth = call}, kDenied, kTriesToTheEnd); break;
        }
        takeAway({.fileSystem = disk, .clock = clock, .root = root}, isRemoval);
        outcome.calls = disk.calls().size();
    }
    const StoreEntry left = listIn(readTextFile(root / "index.json")).entries.front();
    outcome.isOnInTheIndex = left.enabled && !left.removing;

    const StoreFolderFacade folder(platform, root);
    const StoreLockTaking taking = StoreLockProxy::take(folder, clock, {});
    REQUIRE(taking.lock != nullptr);
    const std::vector<StoreEntry> proven =
        EarlierGenerationProxy(folder, RefusalRetryStrategy(clock), *taking.lock, kGame)
            .provenEntries(StoreLimits::kLatestDay)
            .value();
    for (const StoreEntry& entry : proven) {
        const bool isTheOne = entry.addon == nameOf(walk()).addon;
        outcome.isInTheEarlierList = outcome.isInTheEarlierList || isTheOne;
        outcome.isOnInTheEarlierList = outcome.isOnInTheEarlierList || (isTheOne && entry.enabled);
        outcome.hasTheOther = outcome.hasTheOther || !isTheOne;
    }
    return outcome;
}

} // namespace

TEST_CASE("an act that takes an add-on away can stop at any step", "[addons][store]") {
    const bool isRemoval = GENERATE(false, true);
    CAPTURE(isRemoval);
    StoreActPlan plan;
    plan.lay = layTwoLists;
    plan.act = [&](const StoreStage& stage) { return takeAway(stage, isRemoval); };
    plan.calls = callsOfTheAct();
    plan.patience = RefusalPatience::TriesAgain;
    const StepReport report = StoreStepIterator::iterate(plan);
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 69);
}

TEST_CASE("no stop and no refusal lets the earlier list bring an add-on back", "[addons][store]") {
    const bool isRemoval = GENERATE(false, true);
    const auto [way, actsThatTook] =
        GENERATE(CutWay{.way = CutShort::StopBefore, .actsThatTook = 1},
                 CutWay{.way = CutShort::StopWithin, .actsThatTook = 0},
                 CutWay{.way = CutShort::StopAfter, .actsThatTook = 2},
                 CutWay{.way = CutShort::RefuseOnce, .actsThatTook = 10},
                 CutWay{.way = CutShort::RefuseToTheEnd, .actsThatTook = 9});
    CAPTURE(isRemoval, way);
    const std::vector<PlannedCall> calls = callsOfTheAct();
    usize taken = 0;
    for (usize call = 1; call <= calls.size(); ++call) {
        if (way == CutShort::StopWithin && calls.at(call - 1).kind != StoreCallKind::Write) {
            continue;
        }
        const CutOutcome outcome = cutShort(isRemoval, way, call);
        CAPTURE(call);
        CHECK(outcome.calls >= call);
        CHECK((outcome.hasTheOther || way == CutShort::RefuseOnce ||
               way == CutShort::RefuseToTheEnd));
        if (!outcome.isOnInTheIndex) {
            ++taken;
            CHECK_FALSE(outcome.isOnInTheEarlierList);
            CHECK_FALSE((isRemoval && outcome.isInTheEarlierList));
        }
    }
    CHECK(taken == actsThatTook);
}
