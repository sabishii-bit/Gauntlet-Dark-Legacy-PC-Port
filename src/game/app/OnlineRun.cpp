#include "game/app/OnlineRun.h"

#include <future>
#include <utility>

#include "engine/io/File.h"
#if GDL_ENABLE_NETPLAY
#include "engine/net/ClosingTransports.h"

#include "game/online/ExpansionStages.h"
#include "game/online/LivePresentation.h"
#include "game/tower/TowerGateways.h"
#endif
#include "engine/core/Types.h"

#include "game/app/OnlineRunImpl.h"
namespace gdl::game {
#if GDL_ENABLE_NETPLAY
void OnlineRun::Impl::finish() {
    finished = true;
    nativePlay.endShopVisit();
}
#endif
OnlineRun::OnlineRun() = default;
bool OnlineRun::available() {
    return GDL_ENABLE_NETPLAY != 0;
}
OnlineRun::~OnlineRun() {
    close();
}
void OnlineRun::close() {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        if (m_impl->session) {
            m_impl->session->leave();
        }
        auto transport = std::move(m_impl->transport);
        ClosingTransports* closing = m_impl->links.closingTransports;
        m_impl.reset();
        if (closing != nullptr) {
            closing->adopt(std::move(transport));
        }
    }
#else
    m_impl.reset();
#endif
    m_statusTexture.reset();
    m_status.clear();
    m_links.clear();
}
bool OnlineRun::open(RenderDevice& device, const GameServices& services, const Links& links,
                     const std::string& endpoint, const std::string& code, const std::string& build,
                     const std::string& content, std::span<const PartyMember> local,
                     const LevelRef& initial, const PlayOptions& options, bool autoStart,
                     const std::filesystem::path& invitationOutput, bool dropIn) {
    close();
#if GDL_ENABLE_NETPLAY
    if (local.empty() || local.size() > InputCommand::kSeats) {
        status(device, "Online test requires one to four local characters.");
        return false;
    }
    if (!invitationOutput.empty() && std::filesystem::exists(invitationOutput)) {
        status(device, "Invitation output already exists; choose a new file.");
        return false;
    }
    std::string invitation;
    if (!code.empty()) {
        FileStream file(code);
        if (file.size() == 0 || file.size() > 2048) {
            status(device, "Invalid invitation file.");
            return false;
        }
        const auto bytes = file.readExact(static_cast<usize>(file.size()));
        invitation.assign(bytes.begin(), bytes.end());
    }
    if (!connect(device, services, links, endpoint == "local", invitation, build, content,
                 static_cast<u8>(local.size()), dropIn)) {
        return false;
    }
    m_impl->initial = initial;
    m_impl->options = options;
    m_impl->autoStart = autoStart;
    m_impl->invitationOutput = invitationOutput;
    return select(local);
#else
    (void)endpoint;
    (void)code;
    (void)local;
    (void)initial;
    (void)options;
    (void)autoStart;
    (void)invitationOutput;
    (void)dropIn;
    return connect(device, services, links, false, {}, build, content, 1);
#endif
}
bool OnlineRun::connect(RenderDevice& device, const GameServices& services, const Links& links,
                        bool localOnly, const std::string& invitation, const std::string& build,
                        const std::string& content, u8 localPlayers, bool dropIn) {
    close();
#if GDL_ENABLE_NETPLAY
    if (localPlayers == 0 || localPlayers > InputCommand::kSeats) {
        status(device, "Choose one to four local players.");
        return false;
    }
    auto next = std::make_unique<Impl>();
    next->device = &device;
    next->services = services;
    next->links = links;
    next->config = services.config != nullptr ? *services.config : GameConfig{};
    next->services.config = &next->config;
    next->initial = LevelRef::tower();
    next->localPlayers = localPlayers;
    if (services.strings == nullptr || services.levels == nullptr || !services.levels->loaded()) {
        status(device, "Online simulation requires loaded game text and levels.");
        return false;
    }
    std::string identityError;
    next->identityInputs = NativeOnlineIdentity::snapshot(*services.strings, &identityError);
    if (!next->identityInputs) {
        status(device, "Online compatibility check failed: " + identityError);
        return false;
    }
    next->build = build;
    next->content = content;
    next->identityResult = std::async(std::launch::async, [inputs = *next->identityInputs] {
        return NativeOnlineIdentity::capture(inputs);
    });
    if (links.gateways != nullptr) {
        const auto worlds = links.gateways->onlineWorlds();
        next->expansions.assign(worlds.begin(), worlds.end());
    }
    std::string error;
    next->transport = openSessionTransport({localOnly, invitation}, error);
    if (!next->transport) {
        status(device, "Network startup failed: " + error);
        return false;
    }
    next->dropIn = dropIn && invitation.empty();
    next->service = std::make_unique<HostedRoom>(*next->transport, invitation.empty(), localPlayers,
                                                 build, content, next->dropIn,
                                                 ExpansionStages::mask(next->expansions));
    next->session = std::make_unique<OnlineSession>(*next->service, next->service->transport(),
                                                    invitation.empty(), localPlayers);
    if (invitation.empty()) {
        RoomSettings seeded;
        if (next->dropIn) {
            next->service->hostAlone();
            seeded.difficulty = next->config.multiplayer.hostDifficulty;
            seeded.friendlyFire = static_cast<u8>(next->config.multiplayer.hostFriendlyFire);
        }
        seeded.camera = next->config.multiplayer.soloCamera ? 1 : 0;
        seeded.mechanics =
            services.mechanics != nullptr ? services.mechanics->roomBits(next->config.game) : 0;
        next->service->settings(seeded);
    }
    m_impl = std::move(next);
    status(device, std::string(services.strings->get("netplay.connecting")));
    return true;
#else
    (void)services;
    (void)links;
    (void)localOnly;
    (void)invitation;
    (void)build;
    (void)content;
    (void)dropIn;
    (void)localPlayers;
    status(device, "This build does not include the experimental netplay runtime.");
    return false;
#endif
}
std::optional<u8> OnlineRun::inputLead() const {
#if GDL_ENABLE_NETPLAY
    if (m_impl && m_impl->session &&
        m_impl->session->match().phase() != MatchSession::Phase::Offline) {
        return m_impl->session->match().inputLead();
    }
#endif
    return std::nullopt;
}
bool OnlineRun::playing() const {
#if GDL_ENABLE_NETPLAY
    if (m_impl && !m_impl->finished) {
        const auto phase = m_impl->nativePlay.phase();
        return phase == NativeOnlinePlay::Phase::Loading ||
               phase == NativeOnlinePlay::Phase::Resyncing ||
               phase == NativeOnlinePlay::Phase::Playing ||
               phase == NativeOnlinePlay::Phase::Shopping ||
               phase == NativeOnlinePlay::Phase::Paused;
    }
    return false;
#else
    return false;
#endif
}
bool OnlineRun::pause(s32 device) {
#if GDL_ENABLE_NETPLAY
    return m_impl && m_impl->nativePlay.pause(device);
#else
    (void)device;
    return false;
#endif
}
bool OnlineRun::assetsRefused() const {
#if GDL_ENABLE_NETPLAY
    return m_impl && m_impl->service &&
           (m_impl->service->failure() == HostedRoom::Failure::Assets ||
            m_impl->service->assetRefusals() > 0);
#else
    return false;
#endif
}
u64 OnlineRun::simulatedTick() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.simulatedTick() : 0;
#else
    return 0;
#endif
}
u64 OnlineRun::confirmedTick() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.confirmedTick() : 0;
#else
    return 0;
#endif
}
usize OnlineRun::directLinks() const {
#if GDL_ENABLE_NETPLAY
    return m_impl && m_impl->session ? m_impl->session->directLinks() : 0;
#else
    return 0;
#endif
}
void OnlineRun::resume(s32 device) {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        m_impl->nativePlay.resume(device);
    }
#else
    (void)device;
#endif
}
void OnlineRun::menuOver(bool over, std::string line) {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        m_impl->nativePlay.setMenuOver(over);
        m_impl->menuLine = over ? std::move(line) : std::string{};
    }
#else
    (void)over;
    (void)line;
#endif
}
void OnlineRun::notify(std::string line) {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        m_impl->notices.push(std::move(line));
    }
#else
    (void)line;
#endif
}
s32 OnlineRun::hintScrollSeat() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.hintScrollOwner() : -1;
#else
    return -1;
#endif
}
bool OnlineRun::hintScrollShown() const {
#if GDL_ENABLE_NETPLAY
    return m_impl && m_impl->nativePlay.hintScrollShown();
#else
    return false;
#endif
}
u32 OnlineRun::pausedDevices() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.pausedDevices() : 0;
#else
    return 0;
#endif
}
bool OnlineRun::canShop() const {
#if GDL_ENABLE_NETPLAY
    return m_impl && !m_impl->finished && m_impl->nativePlay.canShop();
#else
    return false;
#endif
}
bool OnlineRun::openShop() {
#if GDL_ENABLE_NETPLAY
    return m_impl && !m_impl->finished && m_impl->nativePlay.openShop();
#else
    return false;
#endif
}
std::span<const TowerShopLane> OnlineRun::shopLanes() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.shopLanes() : std::span<const TowerShopLane>{};
#else
    return {};
#endif
}
void OnlineRun::updateShops(f64 seconds, const TowerShopVisits::Inputs& menus) {
#if GDL_ENABLE_NETPLAY
    if (m_impl && !m_impl->finished) {
        m_impl->nativePlay.updateShops(seconds, menus);
    }
#else
    (void)seconds;
    (void)menus;
#endif
}
u32 OnlineRun::shopDevices() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.shopDevices() : 0;
#else
    return 0;
#endif
}
void OnlineRun::followSettings(const GameConfig& local) {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {

        followLivePresentation(m_impl->config, local);
        m_impl->nativePlay.followSettings(local);
    }
#else
    (void)local;
#endif
}
std::optional<Vec3> OnlineRun::cursorAim(s32 device, Vec2 cursor) const {
    if (!m_impl) {
        return std::nullopt;
    }
#if GDL_ENABLE_NETPLAY
    const auto& run = *m_impl;
    for (const auto seat : run.session->seats()) {
        if (run.selection.device(*run.session, seat) != device) {
            continue;
        }
        if (const auto* scene = run.nativePlay.scene()) {
            if (const auto* actor = scene->actor(seat)) {
                return scene->cursorAim(cursor, actor->position());
            }
        }
    }
#else
    (void)device;
    (void)cursor;
#endif
    return std::nullopt;
}
bool OnlineRun::consoleHost() const {
#if GDL_ENABLE_NETPLAY
    return m_impl && m_impl->session && m_impl->session->host();
#else
    return false;
#endif
}
bool OnlineRun::consoleAllowed() const {
#if GDL_ENABLE_NETPLAY
    if (!m_impl || !m_impl->session) {
        return false;
    }
    const auto& match = m_impl->session->match();
    const auto phase = m_impl->nativePlay.phase();
    return (phase == NativeOnlinePlay::Phase::Playing ||
            phase == NativeOnlinePlay::Phase::Paused) &&
           match.phase() == MatchSession::Phase::Running && !match.resyncing() &&
           !match.nativeDraining() && (match.host() || match.consolePermissions());
#else
    return false;
#endif
}
u8 OnlineRun::consoleExpansions() const {
#if GDL_ENABLE_NETPLAY
    if (m_impl && m_impl->session) {
        if (m_impl->session->host()) {
            return ExpansionStages::mask(m_impl->expansions);
        }
        if (const auto* room = m_impl->session->room()) {
            return room->settings.expansions;
        }
    }
#endif
    return 0;
}
bool OnlineRun::setConsolePermissions(bool enabled) {
#if GDL_ENABLE_NETPLAY
    return consoleHost() && m_impl->session->match().setConsolePermissions(enabled);
#else
    (void)enabled;
    return false;
#endif
}
bool OnlineRun::consoleCommand(u8 seat, std::string line) {
#if GDL_ENABLE_NETPLAY
    return consoleAllowed() &&
           m_impl->session->match().requestConsole(ConsoleAction{seat, std::move(line)});
#else
    (void)seat;
    (void)line;
    return false;
#endif
}
const PlayScene* OnlineRun::consoleScene() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.scene() : nullptr;
#else
    return nullptr;
#endif
}
const LevelWorld* OnlineRun::consoleWorld() const {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.world() : nullptr;
#else
    return nullptr;
#endif
}
std::optional<u8> OnlineRun::consoleSeat(s32 device) const {
#if GDL_ENABLE_NETPLAY
    if (m_impl && m_impl->session) {
        for (u8 seat : m_impl->session->seats()) {
            if (m_impl->selection.device(*m_impl->session, seat) == device) {
                return seat;
            }
        }
    }
#else
    (void)device;
#endif
    return std::nullopt;
}
void OnlineRun::consoleCapture(bool captured) {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        m_impl->nativePlay.consoleCapture(captured);
    }
#else
    (void)captured;
#endif
}
void OnlineRun::consoleView(bool hideHud, const std::optional<WorldCamera>& camera) {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        m_impl->nativePlay.consoleView(hideHud, camera);
    }
#else
    (void)hideHud;
    (void)camera;
#endif
}
void OnlineRun::consoleSelect(const std::optional<SceneSelection>& selection) {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        m_impl->nativePlay.consoleSelect(selection);
    }
#else
    (void)selection;
#endif
}
std::vector<std::string> OnlineRun::takeConsoleReplies() {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.takeConsoleReplies() : std::vector<std::string>{};
#else
    return {};
#endif
}
std::optional<SceneSelection> OnlineRun::consolePick(Vec2 cursor) {
#if GDL_ENABLE_NETPLAY
    return m_impl ? m_impl->nativePlay.consolePick(cursor) : std::nullopt;
#else
    (void)cursor;
    return std::nullopt;
#endif
}
}
