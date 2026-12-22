#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/render/RenderDevice.h"
#include "engine/world/WorldCamera.h"

#include "game/characters/CharacterProfile.h"
#include "game/characters/Party.h"
#include "game/hud/PeerLinkPanel.h"
#include "game/online/NetplayMenu.h"
#include "game/online/OnlineLinks.h"
#include "game/online/TowerShopVisits.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/SceneSelection.h"

namespace gdl::game {
struct GameConfig;
struct GameServices;
struct LevelRef;
struct PlayOptions;
class PlayScene;
class LevelWorld;

class OnlineRun {
public:
    static bool available();
    OnlineRun();
    ~OnlineRun();
    OnlineRun(const OnlineRun&) = delete;
    OnlineRun& operator=(const OnlineRun&) = delete;
    OnlineRun(OnlineRun&&) = delete;
    OnlineRun& operator=(OnlineRun&&) = delete;

    using Links = OnlineLinks;
    bool open(RenderDevice& device, const GameServices& services, const Links& links,
              const std::string& endpoint, const std::string& code, const std::string& build,
              const std::string& content, std::span<const PartyMember> local,
              const LevelRef& initial, const PlayOptions& options, bool autoStart = false,
              const std::filesystem::path& invitationOutput = {}, bool dropIn = false);

    void update(const SessionInputs::Frame& devices, const MenuInput& menu, bool read = true);
    bool openLobby(RenderDevice& device, const GameServices& services, const Links& links,
                   const std::string& invitation, const std::string& build,
                   const std::string& content, u8 localPlayers, bool localOnly = false);
    bool select(std::span<const PartyMember> local);
    bool start();
    bool canInvite() const;
    std::string invitation() const;
    std::optional<f32> joinProgress() const;

    struct StartupDelay {
        u8 ticks = 1;
        s32 pingMs = -1;
    };

    std::optional<StartupDelay> startupDelay() const;

    std::optional<u8> inputLead() const;

    bool settings(const RoomSettings& value);
    NetplayMenu::View lobby() const;
    bool playing() const;
    u64 simulatedTick() const;
    u64 confirmedTick() const;

    usize directLinks() const;
    bool pause(s32 device);

    bool assetsRefused() const;

    void resume(s32 device = -1);

    u32 pausedDevices() const;

    bool canShop() const;
    bool openShop();
    std::span<const TowerShopLane> shopLanes() const;
    void updateShops(f64 seconds, const TowerShopVisits::Inputs& menus);
    u32 shopDevices() const;

    void menuOver(bool over, std::string line = {});

    void notify(std::string line);

    s32 hintScrollSeat() const;

    bool hintScrollShown() const;

    void followSettings(const GameConfig& local);
    std::optional<Vec3> cursorAim(s32 device, Vec2 cursor) const;
    bool consoleHost() const;
    bool consoleAllowed() const;
    u8 consoleExpansions() const;
    bool setConsolePermissions(bool enabled);
    bool consoleCommand(u8 seat, std::string line);
    const PlayScene* consoleScene() const;
    const LevelWorld* consoleWorld() const;
    std::optional<u8> consoleSeat(s32 device) const;
    void consoleCapture(bool captured);
    void consoleView(bool hideHud, const std::optional<WorldCamera>& camera);
    void consoleSelect(const std::optional<SceneSelection>& selection);
    std::optional<SceneSelection> consolePick(Vec2 cursor);
    std::vector<std::string> takeConsoleReplies();

    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height, f64 seconds,
                f32 frameBlend);

    void renderScene(RenderDevice& device, const Mat4& projection, f32 width, f32 height,
                     f64 seconds, f32 frameBlend);

    void renderNotices(RenderDevice& device, const Mat4& projection, f32 width, f32 height) const;

    void renderLinks(RenderDevice& device, Extent2D extent) const;

    f32 linksInset() const;

    std::span<const PeerLinkPanel::Row> links() const { return m_links.rows(); }
    void close();
    const std::string& status() const { return m_status; }

    static std::string networkSummary(s32 pingMs);

    struct LinkPeer {
        u8 peer = 0;
        std::vector<u8> seats;

        std::optional<s32> pingMs;
        std::optional<u32> originAgeUs;
        bool quiet = false;
        bool dropped = false;
    };

    static std::vector<PeerLinkPanel::Row>
    linkRows(std::span<const LinkPeer> peers,
             std::span<const std::optional<CharacterProfile>> party);

    static constexpr f64 kLinkRefreshSeconds = 1;

    static constexpr f64 kStallDeadlineSeconds = 15;

    static constexpr f64 kStallNoticeSeconds = 1;

    static std::optional<std::string> stallNotice(f64 stalledSeconds, std::string_view pattern);

private:
    bool linksShown() const;
    bool connect(RenderDevice& device, const GameServices& services, const Links& links,
                 bool localOnly, const std::string& invitation, const std::string& build,
                 const std::string& content, u8 localPlayers, bool dropIn = false);
    void status(RenderDevice& device, std::string message);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::unique_ptr<Texture> m_statusTexture;
    std::string m_status;
    PeerLinkPanel m_links;
};
}
