#pragma once

#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl::test {

enum class StoreCallKind : u8 {
    Look,
    List,
    MakeFolder,
    Create,
    Write,
    Flush,
    Close,
    Open,
    Read,
    Replace,
    MoveToFreeName,
    Remove,
    FlushFolder,
    AskFreeBytes,
    TakeLock,
    CompareLock,
    ProbeLock
};

enum class StoreCallResult : u8 { Done, Otherwise, Refused, Stopped };

struct StoreCall {
    usize number = 0;
    StoreCallKind kind = StoreCallKind::Look;
    std::filesystem::path name;
    std::optional<std::filesystem::path> target = std::nullopt;
    u64 bytes = 0;
    StoreCallResult result = StoreCallResult::Done;
    std::optional<SystemRefusal> refusal = std::nullopt;

    bool operator==(const StoreCall&) const = default;
};

struct ChosenCall {
    std::optional<StoreCallKind> kind = std::nullopt;
    std::optional<std::filesystem::path> name = std::nullopt;
    usize nth = 1;
};

using StoreCallObserver = std::function<void(const StoreCall& ended)>;

inline constexpr SystemRefusal kStoppedRefusal{.number = 0xFFFF'FFFF};

class StoreCallMediator;

class RecordingFileSystemProxy final : public StoreFileSystem {
public:
    RecordingFileSystemProxy(StoreFileSystem& subject, std::filesystem::path root);
    ~RecordingFileSystemProxy() override;
    GDL_NON_COPYABLE_NON_MOVABLE(RecordingFileSystemProxy);

    RecordingFileSystemProxy& refuse(ChosenCall chosen, SystemRefusal refusal, usize times = 1);
    RecordingFileSystemProxy& refuseWhile(ChosenCall chosen, SystemRefusal refusal,
                                          std::function<bool()> lasts);
    RecordingFileSystemProxy& stopBefore(ChosenCall chosen);
    RecordingFileSystemProxy& stopWithin(ChosenCall chosen);
    RecordingFileSystemProxy& stopAfter(ChosenCall chosen);
    RecordingFileSystemProxy& answerLook(const std::filesystem::path& name, FileLook answer);
    RecordingFileSystemProxy& answerLock(FileLockOutcome outcome,
                                         std::optional<SystemRefusal> refusal = std::nullopt,
                                         usize times = 1);
    RecordingFileSystemProxy& answerFreeBytes(u64 bytes);
    RecordingFileSystemProxy& flushForReal();
    RecordingFileSystemProxy& observeCalls(StoreCallObserver observer);

    const std::vector<StoreCall>& calls() const noexcept;
    bool isStopped() const noexcept;

    FileLook look(const std::filesystem::path& path) override;
    FolderLook list(const std::filesystem::path& folder) override;
    FileChange makeFolder(const std::filesystem::path& path) override;
    StoreFileCreation create(const std::filesystem::path& path) override;
    StoreFileOpening open(const std::filesystem::path& path) override;
    FileChange replace(const std::filesystem::path& from, const std::filesystem::path& to) override;
    FileChange moveToFreeName(const std::filesystem::path& from,
                              const std::filesystem::path& to) override;
    FileChange remove(const std::filesystem::path& path) override;
    FileChange flushFolder(const std::filesystem::path& folder) override;
    std::optional<u64> freeBytes(const std::filesystem::path& folder) override;
    StoreLockAttempt tryLock(const std::filesystem::path& path) override;
    FileLockProbe probeLock(const std::filesystem::path& path) override;
    StoreRandomBytes drawRandomBytes() override;

private:
    std::optional<FileLook> answeredLook(const std::filesystem::path& path) const;

    StoreFileSystem& m_subject;
    std::shared_ptr<StoreCallMediator> m_mediator;
    std::vector<std::pair<std::filesystem::path, FileLook>> m_answeredLooks;
    std::deque<std::pair<FileLockOutcome, std::optional<SystemRefusal>>> m_answeredLocks;
    std::optional<u64> m_answeredFreeBytes;
};

} // namespace gdl::test
