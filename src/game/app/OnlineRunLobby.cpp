#include <algorithm>

#include "engine/core/Log.h"

#include "game/app/OnlineRun.h"
#if GDL_ENABLE_NETPLAY
#include "game/rollback/RollbackInputs.h"
#endif
#include "engine/core/Types.h"

#include "game/app/OnlineRunImpl.h"
namespace gdl::game {
#if GDL_ENABLE_NETPLAY
void OnlineRun::Impl::chooseStartupDelay() {
    const auto link = session->linkStatistics();
    const StartupDelay delay{RollbackInputs::leadForPing(link ? link->pingMs : -1),
                             link ? link->pingMs : -1};
    if (!session->adoptStartupDelay(delay.ticks)) {
        return;
    }
    if (!chosenDelay || chosenDelay->ticks != delay.ticks) {
        log::info("Online input delay {} tick(s) for a {} ms round trip", delay.ticks,
                  delay.pingMs);
    }
    chosenDelay = delay;
}
#endif
bool OnlineRun::openLobby(RenderDevice& device, const GameServices& services, const Links& links,
                          const std::string& invitation, const std::string& build,
                          const std::string& content, u8 localPlayers, bool localOnly) {
    if (!connect(device, services, links, localOnly, invitation, build, content, localPlayers,
                 true)) {
        return false;
    }
#if GDL_ENABLE_NETPLAY
    m_impl->interactive = true;
#endif
    return true;
}
bool OnlineRun::select(std::span<const PartyMember> local) {
#if GDL_ENABLE_NETPLAY
    if (m_impl && local.size() == m_impl->localPlayers &&
        m_impl->selection.select(*m_impl->session, local)) {
        m_impl->selected = true;
        return true;
    }
#else
    (void)local;
#endif
    return false;
}
bool OnlineRun::canInvite() const {
#if GDL_ENABLE_NETPLAY
    if (!m_impl || !m_impl->dropIn || m_impl->finished ||
        m_impl->transport->phase() != SessionTransport::Phase::Ready) {
        return false;
    }
    const auto* room = m_impl->session->room();
    if (!room) {
        return false;
    }
    usize taken = 0;
    for (const auto& member : room->members) {
        taken += member.seats.size();
    }
    return taken < room->settings.maxPlayers;
#else
    return false;
#endif
}
std::string OnlineRun::invitation() const {
#if GDL_ENABLE_NETPLAY
    if (canInvite()) {
        return m_impl->transport->invitation();
    }
#endif
    return {};
}
std::optional<f32> OnlineRun::joinProgress() const {
#if GDL_ENABLE_NETPLAY
    if (m_impl && !m_impl->finished && m_impl->session->nativeContract() &&
        m_impl->session->phase() == OnlineSession::Phase::Waiting) {
        return m_impl->session->joinProgress();
    }
#endif
    return std::nullopt;
}
bool OnlineRun::start() {
#if GDL_ENABLE_NETPLAY
    if (!m_impl || !m_impl->interactive || !lobby().canStart ||
        !m_impl->session->adoptStartupDelay(0) || !m_impl->session->ready()) {
        return false;
    }
    m_impl->chosenDelay = StartupDelay{0, -1};
    m_impl->startRequested = true;
    return true;
#else
    return false;
#endif
}
std::optional<OnlineRun::StartupDelay> OnlineRun::startupDelay() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->chosenDelay : std::nullopt;
#else
    return std::nullopt;
#endif
}
bool OnlineRun::settings(const RoomSettings& value) {
#if GDL_ENABLE_NETPLAY
    if (!m_impl || m_impl->startRequested) {
        return false;
    }
    const auto* offered = m_impl->services.mechanics;
    const u8 rules = offered != nullptr ? offered->knownRoomBits() : 0;
    return (value.mechanics & ~rules) == 0 && m_impl->service->settings(value);
#else
    (void)value;
    return false;
#endif
}
NetplayMenu::View OnlineRun::lobby() const {
    NetplayMenu::View view;
    view.status = m_status;
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        const auto& run = *m_impl;
        if (run.finished || run.nativePlay.phase() == NativeOnlinePlay::Phase::Finished ||
            run.nativePlay.phase() == NativeOnlinePlay::Phase::Failed ||
            run.session->phase() == OnlineSession::Phase::Failed) {
            view.page = NetplayMenu::Page::Finished;
            return view;
        }
        view.page = run.session->host() ? NetplayMenu::Page::Host : NetplayMenu::Page::Guest;
        view.host = run.session->host();
        view.localPlayers = run.localPlayers;
        view.selected = run.selected;
        const auto phase = run.session->phase();
        view.connected =
            (phase == OnlineSession::Phase::Lobby || phase == OnlineSession::Phase::Waiting) &&
            run.nativeConfigured && !run.startRequested && run.session->connected();
        if (run.session->host() && run.transport->phase() == SessionTransport::Phase::Ready) {
            view.invitation = run.transport->invitation();
        }
        if (run.services.mechanics != nullptr && run.services.strings != nullptr) {
            for (const MechanicDescriptor* rule : run.services.mechanics->roomRules()) {
                view.rules.emplace_back(run.services.strings->get(rule->label));
            }
        }
        if (const auto* room = run.session->room()) {
            view.settings = room->settings;
            for (const auto& member : room->members) {
                view.players += member.seats.size();
            }
            view.canStart = view.host && view.connected && view.selected;
        }
    }
#endif
    return view;
}
}
