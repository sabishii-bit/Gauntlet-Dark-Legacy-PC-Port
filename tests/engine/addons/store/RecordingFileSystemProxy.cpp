#include "engine/addons/store/RecordingFileSystemProxy.h"

#include <algorithm>
#include <list>
#include <ranges>
#include <span>
#include <utility>

#include "engine/core/SpecialMembers.h"
#include "engine/platform/SharedFileReadAdapter.h"

namespace gdl::test {

namespace {

static_assert(kStoppedRefusal.meaning() == RefusalMeaning::Other);

enum class StopPlace : u8 { Before, Within, After };

struct CallEnd {
    StoreCallResult result = StoreCallResult::Done;
    std::optional<SystemRefusal> refusal = std::nullopt;
    u64 bytes = 0;
};

struct CallCourse {
    usize place = 0;
    std::optional<SystemRefusal> refusal = std::nullopt;
    bool endsWithin = false;
    bool endsAfter = false;
};

class StopObserver {
public:
    StopObserver() = default;
    virtual ~StopObserver() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(StopObserver);

    virtual void runHasStopped() = 0;
};

class CallCounter {
public:
    explicit CallCounter(ChosenCall chosen) : m_chosen(std::move(chosen)) {}

    bool arrivesWith(const StoreCall& call) {
        const bool matches =
            (!m_chosen.kind || *m_chosen.kind == call.kind) &&
            (!m_chosen.name || *m_chosen.name == call.name || call.target == *m_chosen.name);
        m_met += matches ? 1 : 0;
        return matches && m_met == m_chosen.nth;
    }

private:
    ChosenCall m_chosen;
    usize m_met = 0;
};

struct PlannedRefusal {
    CallCounter counter;
    SystemRefusal refusal;
    std::function<bool()> lasts;
    std::optional<StoreCall> refused = std::nullopt;
    bool isOver = false;

    bool refuses(const StoreCall& call) {
        if (isOver) {
            return false;
        }
        if (!refused) {
            if (!counter.arrivesWith(call)) {
                return false;
            }
            refused = call;
        }
        if (refused->kind != call.kind || refused->name != call.name ||
            refused->target != call.target) {
            return false;
        }
        isOver = !lasts();
        return !isOver;
    }
};

struct PlannedStop {
    CallCounter counter;
    StopPlace place = StopPlace::Before;
};

CallEnd endOf(const FileChange& change) {
    if (change.outcome == FileChangeOutcome::Refused) {
        return {.result = StoreCallResult::Refused, .refusal = change.refusal};
    }
    return {.result = change.isDone() ? StoreCallResult::Done : StoreCallResult::Otherwise};
}

CallEnd endOf(const FileLook& look) {
    switch (look.presence) {
    case FilePresence::Unreadable:
        return {.result = StoreCallResult::Refused, .refusal = look.refusal};
    case FilePresence::Absent:
    case FilePresence::FolderAbsent: return {.result = StoreCallResult::Otherwise};
    default: return {.result = StoreCallResult::Done};
    }
}

CallEnd endOf(const FolderLook& look) {
    const CallEnd end = endOf(look.folder);
    const bool isNoFolder = end.result == StoreCallResult::Done && !look.isComplete();
    return isNoFolder ? CallEnd{.result = StoreCallResult::Otherwise} : end;
}

CallEnd endOf(const StoreFileCreation& creation) {
    return endOf(creation.change);
}

CallEnd endOf(const StoreFileOpening& opening) {
    const CallEnd end = endOf(opening.found);
    const bool isNoFile = end.result == StoreCallResult::Done && opening.file == nullptr;
    return isNoFile ? CallEnd{.result = StoreCallResult::Otherwise} : end;
}

CallEnd endOf(const FileReading& reading) {
    switch (reading.outcome) {
    case FileReadOutcome::Whole:
        return {.result = StoreCallResult::Done, .refusal = std::nullopt, .bytes = reading.bytes};
    case FileReadOutcome::CutShort:
        return {
            .result = StoreCallResult::Otherwise, .refusal = std::nullopt, .bytes = reading.bytes};
    case FileReadOutcome::Refused: break;
    }
    return {.result = StoreCallResult::Refused, .refusal = reading.refusal, .bytes = reading.bytes};
}

CallEnd endOf(const StoreLockAttempt& attempt) {
    switch (attempt.outcome) {
    case FileLockOutcome::Taken: return {.result = StoreCallResult::Done};
    case FileLockOutcome::CannotOpen:
    case FileLockOutcome::CannotLock:
        return {.result = StoreCallResult::Refused, .refusal = attempt.refusal};
    default: return {.result = StoreCallResult::Otherwise};
    }
}

CallEnd endOf(const FileLockProbe& probe) {
    return {.result = probe.present ? StoreCallResult::Done : StoreCallResult::Otherwise};
}

CallEnd endOf(const std::optional<u64>& freeBytes) {
    return {.result = freeBytes ? StoreCallResult::Done : StoreCallResult::Refused};
}

CallEnd endOf(bool isStillAtItsName) {
    return {.result = isStillAtItsName ? StoreCallResult::Done : StoreCallResult::Otherwise};
}

FileLook refusedLook(SystemRefusal refusal) {
    return {.presence = FilePresence::Unreadable, .length = 0, .refusal = refusal};
}

FolderLook refusedListing(SystemRefusal refusal) {
    return {.folder = refusedLook(refusal), .names = {}};
}

StoreFileCreation refusedCreation(SystemRefusal refusal) {
    return {.change = FileMoveAdapter::changeOfRefusal(refusal)};
}

StoreFileOpening refusedOpening(SystemRefusal refusal) {
    return {.found = refusedLook(refusal)};
}

FileReading refusedReading(SystemRefusal refusal) {
    return {.outcome = FileReadOutcome::Refused, .bytes = 0, .refusal = refusal};
}

StoreLockAttempt refusedAttempt(SystemRefusal refusal) {
    return {.outcome = FileLockAdapter::outcomeOfOpening(FilePresence::File, refusal),
            .refusal = refusal};
}

FileLockProbe refusedProbe(SystemRefusal refusal) {
    const bool held = refusal.meaning() == RefusalMeaning::Held;
    return {.present = true, .held = held, .writable = held};
}

std::optional<u64> noAnswer(SystemRefusal /*refusal*/) {
    return std::nullopt;
}

bool noLongerThere(SystemRefusal /*refusal*/) {
    return false;
}

} // namespace

class StoreCallMediator {
public:
    explicit StoreCallMediator(std::filesystem::path root) : m_root(std::move(root)) {}

    void plan(PlannedRefusal refusal) { m_refusals.push_back(std::move(refusal)); }
    void plan(PlannedStop stop) { m_stop = std::move(stop); }
    void flushForReal() { m_flushesForReal = true; }
    void observe(StoreCallObserver observer) { m_observer = std::move(observer); }

    bool flushesForReal() const { return m_flushesForReal; }
    bool isStopped() const { return m_isStopped; }
    const std::vector<StoreCall>& calls() const { return m_calls; }

    void join(StopObserver& handle) { m_handles.push_back(&handle); }
    void leave(StopObserver& handle) { std::erase(m_handles, &handle); }

    std::filesystem::path nameOf(const std::filesystem::path& path) const {
        const std::filesystem::path below = path.lexically_relative(m_root);
        return below.empty() || *below.begin() == ".." ? path : below;
    }

    CallCourse begin(StoreCallKind kind, const std::filesystem::path& path,
                     const std::optional<std::filesystem::path>& target) {
        m_calls.push_back({.number = m_calls.size() + 1,
                           .kind = kind,
                           .name = nameOf(path),
                           .target = target ? std::optional(nameOf(*target)) : std::nullopt});
        CallCourse course{.place = m_calls.size() - 1};
        if (!m_isStopped) {
            planRefusal(course);
            planStop(course);
        }
        if (m_isStopped) {
            course.refusal = kStoppedRefusal;
        }
        return course;
    }

    void end(const CallCourse& course, const CallEnd& end) {
        StoreCall& call = m_calls.at(course.place);
        call.result = end.result;
        call.refusal = end.refusal;
        call.bytes = end.bytes;
        if (course.endsAfter) {
            stop();
        }
        if (m_observer) {
            m_observer(call);
        }
    }

    void endRefused(const CallCourse& course, u64 bytes = 0) {
        const StoreCallResult result =
            m_isStopped ? StoreCallResult::Stopped : StoreCallResult::Refused;
        end(course, {.result = result, .refusal = course.refusal, .bytes = bytes});
    }

    void stop() {
        m_isStopped = true;
        for (StopObserver* handle : m_handles) {
            handle->runHasStopped();
        }
    }

    template <typename Act, typename Refused>
    auto pass(StoreCallKind kind, const std::filesystem::path& path,
              const std::optional<std::filesystem::path>& target, const Act& act,
              const Refused& refused) {
        const CallCourse course = begin(kind, path, target);
        if (course.refusal) {
            endRefused(course);
            return refused(*course.refusal);
        }
        auto answer = act();
        end(course, endOf(answer));
        return answer;
    }

private:
    void planRefusal(CallCourse& course) {
        for (PlannedRefusal& planned : m_refusals | std::views::take(m_refusals.size())) {
            if (planned.refuses(m_calls.back()) && !course.refusal) {
                course.refusal = planned.refusal;
            }
        }
    }

    void planStop(CallCourse& course) {
        if (!m_stop || !m_stop->counter.arrivesWith(m_calls.back())) {
            return;
        }
        course.endsAfter = m_stop->place == StopPlace::After;
        course.endsWithin = m_stop->place == StopPlace::Within &&
                            m_calls.back().kind == StoreCallKind::Write && !course.refusal;
        if (!course.endsAfter && !course.endsWithin) {
            stop();
        }
    }

    std::filesystem::path m_root;
    std::vector<StoreCall> m_calls;
    std::list<PlannedRefusal> m_refusals;
    std::optional<PlannedStop> m_stop;
    std::vector<StopObserver*> m_handles;
    StoreCallObserver m_observer;
    bool m_flushesForReal = false;
    bool m_isStopped = false;
};

namespace {

template <typename Handle> class HandleProxy : public StopObserver {
public:
    HandleProxy(std::shared_ptr<StoreCallMediator> mediator, std::unique_ptr<Handle> subject,
                std::filesystem::path path)
        : m_mediator(std::move(mediator)), m_subject(std::move(subject)), m_path(std::move(path)) {
        m_mediator->join(*this);
    }
    ~HandleProxy() override { m_mediator->leave(*this); }
    GDL_NON_COPYABLE_NON_MOVABLE(HandleProxy);

    void runHasStopped() override { m_subject.reset(); }

protected:
    StoreCallMediator& mediator() const { return *m_mediator; }
    const std::shared_ptr<StoreCallMediator>& sharedMediator() const { return m_mediator; }
    Handle& subject() const { return *m_subject; }
    const std::filesystem::path& path() const { return m_path; }

private:
    std::shared_ptr<StoreCallMediator> m_mediator;
    std::unique_ptr<Handle> m_subject;
    std::filesystem::path m_path;
};

class HeldLockProxy final : public HeldStoreLock, private HandleProxy<const HeldStoreLock> {
public:
    using HandleProxy::HandleProxy;

    bool isStillAtItsName() const override {
        return mediator().pass(
            StoreCallKind::CompareLock, path(), {}, [&] { return subject().isStillAtItsName(); },
            noLongerThere);
    }
};

class WritableFileProxy final : public WritableStoreFile, private HandleProxy<WritableStoreFile> {
public:
    using HandleProxy::HandleProxy;

    FileChange write(std::span<const u8> bytes) override {
        const CallCourse course = begin(StoreCallKind::Write);
        if (course.endsWithin) {
            const std::span<const u8> half = bytes.first(bytes.size() / 2);
            subject().write(half);
            mediator().stop();
            mediator().endRefused({.place = course.place, .refusal = kStoppedRefusal}, half.size());
            return refusedChange(kStoppedRefusal);
        }
        return change(course, bytes.size(), [&] { return subject().write(bytes); });
    }

    FileChange flush() override {
        return change(begin(StoreCallKind::Flush), 0, [this] {
            return mediator().flushesForReal() || m_isClosed ? subject().flush() : FileChange{};
        });
    }

    FileChange close() override {
        const CallCourse course = begin(StoreCallKind::Close);
        if (course.refusal) {
            runHasStopped();
        }
        m_isClosed = true;
        return change(course, 0, [this] { return subject().close(); });
    }

    std::unique_ptr<const HeldStoreLock> hold() const override {
        return std::make_unique<HeldLockProxy>(
            sharedMediator(), mediator().isStopped() ? nullptr : subject().hold(), path());
    }

private:
    static FileChange refusedChange(SystemRefusal refusal) {
        return {.outcome = FileChangeOutcome::Refused, .refusal = refusal};
    }

    CallCourse begin(StoreCallKind kind) {
        CallCourse course = mediator().begin(kind, path(), {});
        if (!m_refusal || mediator().isStopped()) {
            return course;
        }
        if (course.endsWithin) {
            mediator().stop();
            return {.place = course.place, .refusal = kStoppedRefusal};
        }
        course.refusal = m_refusal;
        return course;
    }

    template <typename Act> FileChange change(const CallCourse& course, u64 bytes, const Act& act) {
        if (course.refusal) {
            m_refusal = course.refusal;
            mediator().endRefused(course);
            return refusedChange(*course.refusal);
        }
        const FileChange answer = act();
        m_refusal = answer.refusal;
        mediator().end(course, {.result = endOf(answer).result,
                                .refusal = answer.refusal,
                                .bytes = answer.isDone() ? bytes : 0});
        return answer;
    }

    std::optional<SystemRefusal> m_refusal;
    bool m_isClosed = false;
};

class ReadableFileProxy final : public ReadableStoreFile,
                                private HandleProxy<const ReadableStoreFile> {
public:
    ReadableFileProxy(std::shared_ptr<StoreCallMediator> mediator,
                      std::unique_ptr<const ReadableStoreFile> file, std::filesystem::path path)
        : HandleProxy(std::move(mediator), std::move(file), std::move(path)),
          m_length(subject().length()) {}

    u64 length() const override { return m_length; }
    FileReading readAt(u64 offset, std::span<u8> window) const override {
        return mediator().pass(
            StoreCallKind::Read, path(), {}, [&] { return subject().readAt(offset, window); },
            refusedReading);
    }

private:
    u64 m_length;
};

} // namespace

RecordingFileSystemProxy::RecordingFileSystemProxy(StoreFileSystem& subject,
                                                   std::filesystem::path root)
    : m_subject(subject), m_mediator(std::make_shared<StoreCallMediator>(std::move(root))) {}

RecordingFileSystemProxy::~RecordingFileSystemProxy() = default;

RecordingFileSystemProxy& RecordingFileSystemProxy::refuse(ChosenCall chosen, SystemRefusal refusal,
                                                           usize times) {
    return refuseWhile(std::move(chosen), refusal, [left = times]() mutable {
        const bool refusesOnceMore = left > 0;
        left -= refusesOnceMore ? 1 : 0;
        return refusesOnceMore;
    });
}

RecordingFileSystemProxy& RecordingFileSystemProxy::refuseWhile(ChosenCall chosen,
                                                                SystemRefusal refusal,
                                                                std::function<bool()> lasts) {
    m_mediator->plan(PlannedRefusal{
        .counter = CallCounter(std::move(chosen)), .refusal = refusal, .lasts = std::move(lasts)});
    return *this;
}

RecordingFileSystemProxy& RecordingFileSystemProxy::stopBefore(ChosenCall chosen) {
    m_mediator->plan(
        PlannedStop{.counter = CallCounter(std::move(chosen)), .place = StopPlace::Before});
    return *this;
}

RecordingFileSystemProxy& RecordingFileSystemProxy::stopWithin(ChosenCall chosen) {
    m_mediator->plan(
        PlannedStop{.counter = CallCounter(std::move(chosen)), .place = StopPlace::Within});
    return *this;
}

RecordingFileSystemProxy& RecordingFileSystemProxy::stopAfter(ChosenCall chosen) {
    m_mediator->plan(
        PlannedStop{.counter = CallCounter(std::move(chosen)), .place = StopPlace::After});
    return *this;
}

RecordingFileSystemProxy& RecordingFileSystemProxy::answerLook(const std::filesystem::path& name,
                                                               FileLook answer) {
    m_answeredLooks.emplace_back(name, answer);
    return *this;
}

RecordingFileSystemProxy& RecordingFileSystemProxy::answerLock(FileLockOutcome outcome,
                                                               std::optional<SystemRefusal> refusal,
                                                               usize times) {
    m_answeredLocks.insert(m_answeredLocks.end(), times, {outcome, refusal});
    return *this;
}

RecordingFileSystemProxy& RecordingFileSystemProxy::answerFreeBytes(u64 bytes) {
    m_answeredFreeBytes = bytes;
    return *this;
}

RecordingFileSystemProxy& RecordingFileSystemProxy::flushForReal() {
    m_mediator->flushForReal();
    return *this;
}

RecordingFileSystemProxy& RecordingFileSystemProxy::observeCalls(StoreCallObserver observer) {
    m_mediator->observe(std::move(observer));
    return *this;
}

const std::vector<StoreCall>& RecordingFileSystemProxy::calls() const noexcept {
    return m_mediator->calls();
}

bool RecordingFileSystemProxy::isStopped() const noexcept {
    return m_mediator->isStopped();
}

std::optional<FileLook>
RecordingFileSystemProxy::answeredLook(const std::filesystem::path& path) const {
    const auto answered = std::ranges::find(m_answeredLooks, m_mediator->nameOf(path),
                                            &std::pair<std::filesystem::path, FileLook>::first);
    return answered == m_answeredLooks.end() ? std::nullopt : std::optional(answered->second);
}

FileLook RecordingFileSystemProxy::look(const std::filesystem::path& path) {
    const auto act = [&] {
        const std::optional<FileLook> answered = answeredLook(path);
        return answered ? *answered : m_subject.look(path);
    };
    return m_mediator->pass(StoreCallKind::Look, path, {}, act, refusedLook);
}

FolderLook RecordingFileSystemProxy::list(const std::filesystem::path& folder) {
    const auto act = [&] {
        const std::optional<FileLook> answered = answeredLook(folder);
        if (answered && answered->presence != FilePresence::Folder) {
            return FolderLook{.folder = *answered, .names = {}};
        }
        FolderLook listing = m_subject.list(folder);
        for (ListedName& listed : listing.names) {
            listed.look = answeredLook(folder / listed.name).value_or(listed.look);
        }
        return listing;
    };
    return m_mediator->pass(StoreCallKind::List, folder, {}, act, refusedListing);
}

FileChange RecordingFileSystemProxy::makeFolder(const std::filesystem::path& path) {
    return m_mediator->pass(
        StoreCallKind::MakeFolder, path, {}, [&] { return m_subject.makeFolder(path); },
        FileMoveAdapter::changeOfRefusal);
}

StoreFileCreation RecordingFileSystemProxy::create(const std::filesystem::path& path) {
    const auto act = [&] {
        StoreFileCreation created = m_subject.create(path);
        if (created.file) {
            created.file =
                std::make_unique<WritableFileProxy>(m_mediator, std::move(created.file), path);
        }
        return created;
    };
    return m_mediator->pass(StoreCallKind::Create, path, {}, act, refusedCreation);
}

StoreFileOpening RecordingFileSystemProxy::open(const std::filesystem::path& path) {
    const auto act = [&] {
        const std::optional<FileLook> answered = answeredLook(path);
        if (answered && answered->presence != FilePresence::File) {
            return StoreFileOpening{.found = *answered};
        }
        StoreFileOpening opened = m_subject.open(path);
        if (opened.file) {
            opened.file =
                std::make_unique<ReadableFileProxy>(m_mediator, std::move(opened.file), path);
        }
        return opened;
    };
    return m_mediator->pass(StoreCallKind::Open, path, {}, act, refusedOpening);
}

FileChange RecordingFileSystemProxy::replace(const std::filesystem::path& from,
                                             const std::filesystem::path& to) {
    return m_mediator->pass(
        StoreCallKind::Replace, from, to, [&] { return m_subject.replace(from, to); },
        FileMoveAdapter::changeOfRefusal);
}

FileChange RecordingFileSystemProxy::moveToFreeName(const std::filesystem::path& from,
                                                    const std::filesystem::path& to) {
    return m_mediator->pass(
        StoreCallKind::MoveToFreeName, from, to, [&] { return m_subject.moveToFreeName(from, to); },
        FileMoveAdapter::changeOfRefusal);
}

FileChange RecordingFileSystemProxy::remove(const std::filesystem::path& path) {
    return m_mediator->pass(
        StoreCallKind::Remove, path, {}, [&] { return m_subject.remove(path); },
        FileMoveAdapter::changeOfRefusal);
}

FileChange RecordingFileSystemProxy::flushFolder(const std::filesystem::path& folder) {
    const auto act = [&] {
        return m_mediator->flushesForReal() ? m_subject.flushFolder(folder) : FileChange{};
    };
    return m_mediator->pass(StoreCallKind::FlushFolder, folder, {}, act,
                            FileMoveAdapter::changeOfRefusal);
}

std::optional<u64> RecordingFileSystemProxy::freeBytes(const std::filesystem::path& folder) {
    const auto act = [&] {
        return m_answeredFreeBytes ? m_answeredFreeBytes : m_subject.freeBytes(folder);
    };
    return m_mediator->pass(StoreCallKind::AskFreeBytes, folder, {}, act, noAnswer);
}

StoreLockAttempt RecordingFileSystemProxy::tryLock(const std::filesystem::path& path) {
    const auto act = [&] {
        if (!m_answeredLocks.empty()) {
            const auto [outcome, refusal] = m_answeredLocks.front();
            m_answeredLocks.pop_front();
            return StoreLockAttempt{.outcome = outcome, .refusal = refusal};
        }
        StoreLockAttempt attempt = m_subject.tryLock(path);
        if (attempt.lock) {
            attempt.lock =
                std::make_unique<HeldLockProxy>(m_mediator, std::move(attempt.lock), path);
        }
        return attempt;
    };
    return m_mediator->pass(StoreCallKind::TakeLock, path, {}, act, refusedAttempt);
}

FileLockProbe RecordingFileSystemProxy::probeLock(const std::filesystem::path& path) {
    return m_mediator->pass(
        StoreCallKind::ProbeLock, path, {}, [&] { return m_subject.probeLock(path); },
        refusedProbe);
}

StoreRandomBytes RecordingFileSystemProxy::drawRandomBytes() {
    return m_subject.drawRandomBytes();
}

} // namespace gdl::test
