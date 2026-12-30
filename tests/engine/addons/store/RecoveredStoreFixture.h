#pragma once

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreRecoveryBuilder.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl::test::recovered {

using Names = std::vector<std::string>;
using Edit = std::function<void(SampleEntry&)>;

inline constexpr VersionNumbers kGame{1, 2, 0};
inline constexpr usize kTriesToTheEnd = 41;
inline constexpr u32 kToday = kSampleDay + 5;
inline constexpr std::string_view kIndex = "index.json";
inline constexpr std::string_view kEarlier = "index.json.previous";
inline constexpr std::string_view kDamaged = "index.json.damaged";
inline constexpr std::string_view kHalfAList = R"({"schema": 1, "pack)";

constexpr SystemRefusal refusalOf(RefusalMeaning meaning) {
    return {.number = std::ranges::find(kRefusalNumbers, meaning, &RefusalNumber::meaning)->number};
}

inline constexpr SystemRefusal kDenied = refusalOf(RefusalMeaning::Denied);
inline constexpr SystemRefusal kFull = refusalOf(RefusalMeaning::Full);

const SamplePackage& cave();
const SamplePackage& lamp();
const SamplePackage& maze();
const SamplePackage& walk();
const SamplePackage& laterWalk();
SamplePackage withOtherBytes(SamplePackage package);

SampleEntry entryOf(const SamplePackage& package, const Edit& edit = {});
void switchOn(SampleEntry& entry);
void receive(SampleEntry& entry);
void markRemoved(SampleEntry& entry);
void breakIt(SampleEntry& entry);
void settle(SampleEntry& entry);

std::string textOf(const std::vector<SampleEntry>& entries);
IndexReading readingOf(std::string_view text);
FileLook lookWith(FilePresence presence);
std::string wordsOf(const StoreEntry& entry);
Names wordsOf(const StoreIndexMemento& index);
std::string in(std::string_view folder, const SamplePackage& package);
Finding noteOf(AddonCode code, const std::vector<u64>& counts);

struct AskedJudge {
    PackageJudge judge;
    std::vector<IntakeDepth> depths;
    bool hasNoMemory = false;
};

class RecoveredStoreFixture {
public:
    explicit RecoveredStoreFixture(std::string_view name = "store-recovery");

    StoreFolderBuilder& builder() { return m_builder; }
    HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    StoreClockProxy& clock() { return m_clock; }
    AskedJudge& judge() { return m_judge; }
    std::stop_source& stop() { return m_stop; }
    std::filesystem::path root() const { return m_folder.root(); }

    IndexLoading load();
    StoreRecovery recover(const IndexLoading& loaded, StoreIndexMemento swept,
                          const std::stop_token& stop = {});
    StoreRecovery recover(const std::stop_token& stop = {});
    bool isSettled();

    FolderSnapshot picture() const;
    bool has(std::string_view name) const;
    std::string text(std::string_view name) const;
    StoreIndexMemento list() const;
    Names words() const;
    std::vector<StoreCall> calls(StoreCallKind kind) const;
    usize publishes() const;

private:
    HostileFolderBuilder m_scratch;
    StoreFolderBuilder m_builder;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_folder;
    StoreClockProxy m_clock;
    AskedJudge m_judge;
    std::stop_source m_stop;
    std::unique_ptr<const HeldStoreLock> m_lock;
    usize m_callsBefore = 0;
};

} // namespace gdl::test::recovered
