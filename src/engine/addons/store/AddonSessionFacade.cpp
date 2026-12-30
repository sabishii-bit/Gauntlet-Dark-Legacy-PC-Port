#include "engine/addons/store/AddonSessionFacade.h"

#include <chrono>
#include <concepts>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/MountPlanBuilder.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/PackageMountBuilder.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/addons/store/UseDayObserver.h"
#include "engine/core/Assert.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

std::string spelled(AddonCode code, const std::optional<SystemRefusal>& refusal = std::nullopt) {
    const std::string_view spelling = AddonCodeFlyweight::row(code).spelling;
    return refusal ? std::format("{} (system error {})", spelling, refusal->number)
                   : std::string(spelling);
}

void tellOpening(const StoreOpening& opening, std::string_view root) {
    if (opening.note) {
        log::warn("add-ons: the store at {} was put in order: {}", root,
                  spelled(opening.note->code));
    }
    if (!opening.code) {
        return;
    }
    const std::string code = spelled(*opening.code, opening.refusal);
    if (opening.mode == StoreMode::Unavailable) {
        log::warn("add-ons: the store at {} is not used in this run: {}", root, code);
    } else {
        log::warn("add-ons: a change to the store at {} waits to be saved: {}", root, code);
    }
}

void tellLeftOut(const PackageMount& mount) {
    if (mount.keptOutBy.has_value()) {
        log::warn("add-on {} ({}) left out: {}", mount.entry.addon.text(),
                  packageIdText(mount.entry.id), spelled(*mount.keptOutBy));
    }
}

struct MountTally {
    usize planned = 0;
    usize mounted = 0;
    u64 bytes = 0;

    void take(const PackageMount& mount) {
        if (mount.mounted != nullptr) {
            ++mounted;
            bytes += mount.entry.fileBytes;
        }
    }

    void tell(std::chrono::milliseconds elapsed) const {
        constexpr f64 kBytesOfAMebibyte = 1'048'576.0;
        log::info("add-ons: {} of {} mounted, {:.2f} MiB in {:.2f} s", mounted, planned,
                  static_cast<f64>(bytes) / kBytesOfAMebibyte,
                  std::chrono::duration<f64>(elapsed).count());
    }
};

std::optional<StoredAddonId> addonOf(const std::optional<AddonFromAFolder>& played) {
    return played ? StoredAddonId::fromText(played->mounted->addon) : std::nullopt;
}

class HeldFileClockProxy final : public StoreClock {
public:
    explicit HeldFileClockProxy(StoreClock& subject) noexcept : m_subject(subject) {}

    u32 today() const override { return m_subject.today(); }
    std::chrono::milliseconds now() const override { return m_subject.now(); }

    StoreWait wait(std::chrono::milliseconds pause) override {
        const std::chrono::milliseconds moment = m_subject.now();
        if (!m_end) {
            m_end = moment + StoreLimits::kLongestRefusalWait;
        }
        return moment < *m_end ? m_subject.wait(pause) : StoreWait::Stopped;
    }

private:
    StoreClock& m_subject;
    std::optional<std::chrono::milliseconds> m_end;
};

void tellFailure(std::string_view reason) noexcept {
    try {
        log::warn("add-ons: the work on the store ended with a failure: {}", reason);
    } catch (...) {
        std::fputs("add-ons: the work on the store ended with a failure\n", stderr);
    }
}

template <std::invocable Act> bool endsWithoutFailure(const Act& act) noexcept {
    try {
        act();
        return true;
    } catch (const std::exception& failure) {
        tellFailure(failure.what());
    } catch (...) {
        tellFailure("unknown");
    }
    return false;
}

} // namespace

class AddonSessionFacade::SessionClockProxy final : public StoreClock {
public:
    SessionClockProxy(StoreClock& subject, std::stop_token stop) noexcept
        : m_subject(subject), m_stop(std::move(stop)) {}

    void beginClosing() noexcept { m_closingWaits = StoreLimits::kClosingPublishTries - 1; }

    u32 today() const override { return m_subject.today(); }
    std::chrono::milliseconds now() const override { return m_subject.now(); }

    StoreWait wait(std::chrono::milliseconds pause) override {
        if (!m_closingWaits) {
            return m_subject.waitUnlessStopped(pause, m_stop);
        }
        if (*m_closingWaits == 0) {
            return StoreWait::Stopped;
        }
        --*m_closingWaits;
        return m_subject.wait(StoreLimits::kClosingPublishPause);
    }

private:
    StoreClock& m_subject;
    std::stop_token m_stop;
    std::optional<u32> m_closingWaits;
};

struct AddonSessionFacade::SessionNote {
    std::optional<PackageId> stopped = std::nullopt;
    AddonCode code = AddonCode::End;
    std::shared_ptr<const MountedAddonList> listAtTheLevelStart = nullptr;
};

class AddonSessionFacade::SessionNoteMediator {
public:
    void tell(const SessionNote& note) noexcept {
        endsWithoutFailure([&] {
            const std::scoped_lock held(m_guard);
            if (!m_isClosed) {
                m_notes.push_back(note);
                m_wakesTheStore.notify_one();
            }
        });
    }

    std::vector<SessionNote> takeToldSoFar() {
        const std::scoped_lock held(m_guard);
        return std::exchange(m_notes, {});
    }

    std::vector<SessionNote> awaitNotes() {
        std::unique_lock held(m_guard);
        m_wakesTheStore.wait(held, [this] { return m_isClosed || !m_notes.empty(); });
        return std::exchange(m_notes, {});
    }

    void close() {
        const std::scoped_lock held(m_guard);
        m_isClosed = true;
        m_wakesTheStore.notify_one();
    }

private:
    std::mutex m_guard;
    std::condition_variable m_wakesTheStore;
    std::vector<SessionNote> m_notes;
    bool m_isClosed = false;
};

AddonSessionFacade::AddonSessionFacade()
    : m_listAfterAFailure(std::make_shared<const MountedAddonList>(
          MountedAddonList{.mode = StoreMode::Unavailable, .settled = true, .rows = {}})),
      m_shown(m_outcome.list()), m_notes(std::make_shared<SessionNoteMediator>()) {}

AddonSessionFacade::~AddonSessionFacade() {
    close();
}

void AddonSessionFacade::open(AddonSessionRequest request) {
    GDL_VERIFY(m_clock == nullptr, "a session opens its store once");
    if (!endsWithoutFailure([&] { begin(std::move(request)); })) {
        giveUp();
    }
}

void AddonSessionFacade::begin(AddonSessionRequest request) {
    m_outcome = RunOutcomeBuilder(request.played);
    show(m_outcome.list());
    m_listAfterAFailure = std::make_shared<const MountedAddonList>(MountedAddonList{
        .mode = StoreMode::Unavailable, .settled = true, .rows = m_outcome.list()->rows});
    m_place = paths::utf8(request.named.value_or(request.installation / kStoreRootName));
    m_clock = std::make_unique<SessionClockProxy>(request.means.clock, m_stop.get_token());
    m_useDay = std::make_unique<UseDayObserver>(
        *m_clock, request.played.transform(
                      [](const AddonFromAFolder& played) { return played.mounted->id; }));
    m_thread = std::jthread([this, given = std::move(request)] { run(given); });
}

std::shared_ptr<const MountedAddonList> AddonSessionFacade::mounted() const {
    const std::scoped_lock held(m_guard);
    return m_shown;
}

void AddonSessionFacade::noteStopped(const PackageId& id, AddonCode code) noexcept {
    m_notes->tell({.stopped = id, .code = code});
}

void AddonSessionFacade::noteLevelStarted() noexcept {
    endsWithoutFailure([this] { m_notes->tell({.listAtTheLevelStart = mounted()}); });
}

void AddonSessionFacade::close() noexcept {
    m_notes->close();
    m_stop.request_stop();
    if (m_thread.joinable()) {
        m_thread.join();
    }
    if (m_store != nullptr) {
        endsWithoutFailure([this] { publishWhatWaits(); });
    }
    endsWithoutFailure([this] { letPackagesGo(); });
    m_store.reset();
}

void AddonSessionFacade::run(const AddonSessionRequest& request) {
    const bool isOpened = endsWithoutFailure([&] {
        openStore(request);
        mountInOrder(request);
    });
    if (!isOpened) {
        giveUp();
    }
    if (m_store == nullptr && mounted()->rows.empty()) {
        m_notes->close();
    }
    for (std::vector<SessionNote> notes = m_notes->awaitNotes(); !notes.empty();
         notes = m_notes->awaitNotes()) {
        if (!endsWithoutFailure([&] { takeNotes(notes); })) {
            giveUp();
        }
    }
}

void AddonSessionFacade::openStore(const AddonSessionRequest& request) {
    const StoreMeans means{.fileSystem = request.means.fileSystem,
                           .clock = *m_clock,
                           .game = request.means.game,
                           .judge = request.means.judge,
                           .patience = request.means.patience};
    StoreOpening opening = StoreOpenFacade(means, request.installation)
                               .open({.named = request.named,
                                      .patience = LockPatience::WaitsForHolder,
                                      .modeObserver = [this](StoreMode mode) { takeMode(mode); }},
                                     m_stop.get_token());
    if (m_stop.stop_requested()) {
        opening.code.reset();
    }
    tellOpening(opening, m_place);
    takeMode(opening.mode, opening.mode == StoreMode::Unavailable ? opening.code : std::nullopt);
    m_store = std::move(opening.store);
}

void AddonSessionFacade::mountInOrder(const AddonSessionRequest& request) {
    if (m_store == nullptr || m_stop.stop_requested()) {
        return;
    }
    const std::chrono::milliseconds begin = m_clock->now();
    std::vector<StoreEntry>& entries = m_wanted.emplace(m_store->index()).entries;
    const MountPlan plan = MountPlanBuilder::build(entries, {}, addonOf(request.played));
    m_outcome.takePlan(plan, entries);
    show(m_outcome.list());

    HeldFileClockProxy heldFileClock(*m_clock);
    const StoreMeans& means = m_store->means();
    const PackageMountBuilder builder(
        StoredPackageRuleChain(m_store->folder(), means.judge,
                               RefusalRetryStrategy(heldFileClock, means.patience)),
        RefusalRetryStrategy(request.means.clock, means.patience),
        [notes = m_notes](const PackageId& id, AddonCode code) {
            notes->tell({.stopped = id, .code = code});
        });
    MountTally tally{.planned = plan.mounts.size()};
    for (const PlannedMount& planned : plan.mounts) {
        StoreEntry& entry = entries[planned.place];
        PackageMount mount = builder.build(entry, m_stop.get_token());
        if (m_stop.stop_requested()) {
            return;
        }
        tellLeftOut(mount);
        tally.take(mount);
        m_outcome.takeMount(std::move(mount), entry);
        takeNotes(m_notes->takeToldSoFar());
    }
    tally.tell(m_clock->now() - begin);
    m_useDay->takeUse(PackageClass::Local, *m_outcome.list(), entries);
    saveChanges();
}

void AddonSessionFacade::takeNotes(const std::vector<SessionNote>& notes) {
    bool isDue = false;
    for (const SessionNote& note : notes) {
        if (note.stopped) {
            const StopOutcome outcome = m_outcome.takeStop(*note.stopped, note.code, entries());
            isDue = outcome == StopOutcome::ListedAndNoted || isDue;
        } else {
            const UseOutcome outcome =
                m_useDay->takeUse(PackageClass::Shared, *note.listAtTheLevelStart, entries());
            isDue = outcome == UseOutcome::NotedToSave || isDue;
        }
    }
    show(m_outcome.list());
    if (isDue) {
        saveChanges();
    }
}

std::span<StoreEntry> AddonSessionFacade::entries() noexcept {
    return m_wanted ? std::span<StoreEntry>(m_wanted->entries) : std::span<StoreEntry>();
}

void AddonSessionFacade::takeMode(StoreMode mode, std::optional<AddonCode> code) {
    m_outcome.takeMode(mode, code);
    show(m_outcome.list());
}

void AddonSessionFacade::show(std::shared_ptr<const MountedAddonList> list) {
    const std::scoped_lock held(m_guard);
    m_shown = std::move(list);
}

void AddonSessionFacade::giveUp() noexcept {
    m_wanted.reset();
    if (!endsWithoutFailure([this] { takeMode(StoreMode::Unavailable); })) {
        show(m_listAfterAFailure);
    }
}

bool AddonSessionFacade::hasUnsavedChanges() const {
    return m_wanted && *m_wanted != m_store->index();
}

void AddonSessionFacade::saveChanges() {
    if (!hasUnsavedChanges() || m_stop.stop_requested()) {
        return;
    }
    if (const std::optional<PublishRefusal> refusal = m_store->publish(*m_wanted)) {
        log::warn("add-ons: a change to the store at {} waits to be saved: {}, {}", m_place,
                  spelled(AddonCode::StorePublishDeferred),
                  spelled(refusal->code, refusal->refusal));
    }
}

void AddonSessionFacade::publishWhatWaits() {
    if (!hasUnsavedChanges() && !m_store->unpublished()) {
        return;
    }
    m_clock->beginClosing();
    if (const std::optional<PublishRefusal> refusal =
            m_store->publish(m_wanted ? *m_wanted : m_store->index())) {
        log::warn("add-ons: the last change to the store could not be saved: {}",
                  spelled(refusal->code, refusal->refusal));
    }
}

void AddonSessionFacade::letPackagesGo() {
    const std::shared_ptr<const MountedAddonList> last = mounted();
    show(std::make_shared<const MountedAddonList>(MountedAddonList{
        .mode = last->mode, .modeCode = last->modeCode, .settled = last->settled, .rows = {}}));
    m_listAfterAFailure.reset();
    m_outcome = RunOutcomeBuilder();
}

} // namespace gdl
