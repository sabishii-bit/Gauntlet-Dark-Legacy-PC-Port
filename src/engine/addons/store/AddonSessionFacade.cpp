#include "engine/addons/store/AddonSessionFacade.h"

#include <chrono>
#include <concepts>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreRootRuleChain.h"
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

void tellOpening(const StoreOpening& opening, const AddonSessionRequest& request) {
    const std::string root =
        paths::utf8(request.named.value_or(request.installation / kStoreRootName));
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

AddonSessionFacade::AddonSessionFacade()
    : m_listAfterAFailure(std::make_shared<const MountedAddonList>(
          MountedAddonList{.mode = StoreMode::Unavailable, .settled = true, .rows = {}})),
      m_shown(m_outcome.list()) {}

AddonSessionFacade::~AddonSessionFacade() {
    close();
}

void AddonSessionFacade::open(AddonSessionRequest request) {
    GDL_VERIFY(m_clock == nullptr, "a session opens its store once");
    const bool isStarted = endsWithoutFailure([&] {
        m_clock = std::make_unique<SessionClockProxy>(request.means.clock, m_stop.get_token());
        m_thread = std::jthread([this, given = std::move(request)] {
            if (!endsWithoutFailure([&] { openStore(given); })) {
                show(m_listAfterAFailure);
            }
        });
    });
    if (!isStarted) {
        show(m_listAfterAFailure);
    }
}

std::shared_ptr<const MountedAddonList> AddonSessionFacade::mounted() const {
    const std::scoped_lock held(m_guard);
    return m_shown;
}

void AddonSessionFacade::close() noexcept {
    m_stop.request_stop();
    if (m_thread.joinable()) {
        m_thread.join();
    }
    if (m_store != nullptr) {
        endsWithoutFailure([this] { publishWhatWaits(); });
        m_store.reset();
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
    tellOpening(opening, request);
    takeMode(opening.mode, opening.mode == StoreMode::Unavailable ? opening.code : std::nullopt);
    m_store = std::move(opening.store);
}

void AddonSessionFacade::takeMode(StoreMode mode, std::optional<AddonCode> code) {
    m_outcome.takeMode(mode, code);
    show(m_outcome.list());
}

void AddonSessionFacade::show(std::shared_ptr<const MountedAddonList> list) {
    const std::scoped_lock held(m_guard);
    m_shown = std::move(list);
}

void AddonSessionFacade::publishWhatWaits() {
    if (!m_store->unpublished()) {
        return;
    }
    m_clock->beginClosing();
    if (const std::optional<PublishRefusal> refusal = m_store->publish(m_store->index())) {
        log::warn("add-ons: the last change to the store could not be saved: {}",
                  spelled(refusal->code, refusal->refusal));
    }
}

} // namespace gdl
