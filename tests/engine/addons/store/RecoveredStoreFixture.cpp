#include "engine/addons/store/RecoveredStoreFixture.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <iterator>
#include <new>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreRecoveryBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"

#include "game/addons/StoredLabelsBuilder.h"

namespace gdl::test::recovered {

const SamplePackage& cave() {
    static const SamplePackage kPackage = SamplePackage::of("cave");
    return kPackage;
}

const SamplePackage& lamp() {
    static const SamplePackage kPackage = SamplePackage::of("lamp");
    return kPackage;
}

const SamplePackage& maze() {
    static const SamplePackage kPackage = SamplePackage::of("maze");
    return kPackage;
}

const SamplePackage& walk() {
    static const SamplePackage kPackage = SamplePackage::of("walk");
    return kPackage;
}

const SamplePackage& laterWalk() {
    static const SamplePackage kPackage = SamplePackage::of("walk", 7);
    return kPackage;
}

SamplePackage withOtherBytes(SamplePackage package) {
    package.bytes.back() ^= 1U;
    return package;
}

SampleEntry entryOf(const SamplePackage& package, const Edit& edit) {
    SampleEntry entry(package);
    if (edit) {
        edit(entry);
    }
    return entry;
}

void switchOn(SampleEntry& entry) {
    entry.enabled = true;
}

void receive(SampleEntry& entry) {
    entry.state = "received";
}

void markRemoved(SampleEntry& entry) {
    entry.removing = true;
}

void breakIt(SampleEntry& entry) {
    entry.state = "kept";
}

void settle(SampleEntry& entry) {
    entry.enabled = true;
    entry.settings = {{.name = "pace", .json = "3"}};
    entry.carried = {{.name = "later", .json = "[1,2]"}};
}

std::string textOf(const std::vector<SampleEntry>& entries) {
    return StoreFolderBuilder::indexText(entries);
}

IndexReading readingOf(std::string_view text) {
    return StoreIndexReadBuilder::build(text, kGame, StoreLimits::kLatestDay);
}

FileLook lookWith(FilePresence presence) {
    return {.presence = presence, .length = 0, .refusal = std::nullopt};
}

std::string wordsOf(const StoreEntry& entry) {
    std::string words = std::format("{}.{} {}", entry.addon.text(), entry.labels.version.at(2),
                                    kStoredStateWords.at(std::to_underlying(entry.state)));
    for (const auto& [isSo, word] :
         {std::pair{entry.enabled, "on"}, std::pair{entry.adopted, "adopted"},
          std::pair{entry.removing, "removing"}}) {
        words += isSo ? std::format(" {}", word) : "";
    }
    return entry.problem.empty() ? words : words + " " + entry.problem;
}

Names wordsOf(const StoreIndexMemento& index) {
    Names words;
    for (const StoreEntry& entry : index.entries) {
        words.push_back(wordsOf(entry));
    }
    return words;
}

std::string in(std::string_view folder, const SamplePackage& package) {
    return std::format("{}/{}", folder, package.fileName());
}

Finding noteOf(AddonCode code, const std::vector<u64>& counts) {
    Finding note{.code = code};
    std::ranges::transform(counts, note.values.begin(), RefusalValue::ofInteger);
    return note;
}

RecoveredStoreFixture::RecoveredStoreFixture(std::string_view name)
    : m_scratch(name), m_builder(m_scratch.path() / "store"),
      m_disk(m_platform, m_scratch.path() / "store"), m_folder(m_disk, m_scratch.path() / "store"),
      m_judge{.judge = game::StoredLabelsBuilder::judgeOf("1.2.0"), .depths = {}} {
    m_builder.file("notes.txt", "mine");
    m_clock.setDay(kToday);
}

IndexLoading RecoveredStoreFixture::load() {
    if (!std::filesystem::exists(root())) {
        m_builder.build();
    }
    if (m_lock == nullptr) {
        m_lock = StoreLockProxy::take(m_folder, m_clock, {}).lock;
        REQUIRE(m_lock != nullptr);
    }
    IndexLoading loaded = IndexLoadChain(m_folder, m_clock, kGame).load();
    m_callsBefore = m_disk.calls().size();
    return loaded;
}

StoreRecovery RecoveredStoreFixture::recover(const IndexLoading& loaded, StoreIndexMemento swept,
                                             const std::stop_token& stop) {
    const StoreRecoveryBuilder builder(
        {.folder = m_folder,
         .clock = m_clock,
         .lock = *m_lock,
         .game = kGame,
         .judge =
             [this](PackageSource& source, IntakeDepth depth, const PackageId& id) {
                 if (m_judge.hasNoMemory) {
                     throw std::bad_alloc();
                 }
                 m_judge.depths.push_back(depth);
                 return m_judge.judge(source, depth, id);
             },
         .patience = RefusalPatience::TriesAgain});
    return builder.recover(loaded, std::move(swept), stop);
}

StoreRecovery RecoveredStoreFixture::recover(const std::stop_token& stop) {
    const IndexLoading loaded = load();
    return recover(loaded, loaded.reading.index, stop);
}

bool RecoveredStoreFixture::isSettled() {
    const FolderSnapshot before = picture();
    const StoreRecovery again = recover();
    return picture() == before && again.restored == 0 && again.adopted == 0 && !again.note &&
           !again.code && !again.refusal;
}

FolderSnapshot RecoveredStoreFixture::picture() const {
    return FolderSnapshotBuilder::build(root());
}

bool RecoveredStoreFixture::has(std::string_view name) const {
    return std::filesystem::exists(root() / name);
}

std::string RecoveredStoreFixture::text(std::string_view name) const {
    return readTextFile(root() / name);
}

StoreIndexMemento RecoveredStoreFixture::list() const {
    IndexReading reading = readingOf(text(kIndex));
    REQUIRE(reading.verdict == IndexVerdict::Sound);
    REQUIRE(reading.dropped == 0);
    return std::move(reading.index);
}

Names RecoveredStoreFixture::words() const {
    return wordsOf(list());
}

std::vector<StoreCall> RecoveredStoreFixture::calls(StoreCallKind kind) const {
    std::vector<StoreCall> calls;
    std::copy_if(m_disk.calls().begin() + static_cast<std::ptrdiff_t>(m_callsBefore),
                 m_disk.calls().end(), std::back_inserter(calls),
                 [&](const StoreCall& call) { return call.kind == kind; });
    return calls;
}

usize RecoveredStoreFixture::publishes() const {
    return static_cast<usize>(std::ranges::count(calls(StoreCallKind::Replace),
                                                 std::optional<std::filesystem::path>(kIndex),
                                                 &StoreCall::target));
}

} // namespace gdl::test::recovered
