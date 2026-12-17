#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>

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
/** Online runtime shared by the menu and development launcher. Transport/admission are
 * independent of presentation; selected local characters remain owned by their machine.
 * Completed shops return authenticated local checkpoints to the application. */
class OnlineRun {
public:
    static bool available();
    OnlineRun();
    ~OnlineRun();
    OnlineRun(const OnlineRun&) = delete;
    OnlineRun& operator=(const OnlineRun&) = delete;
    OnlineRun(OnlineRun&&) = delete;
    OnlineRun& operator=(OnlineRun&&) = delete;
    /** The run holds its links and hands them to the online game it opens. */
    using Links = OnlineLinks;
    bool open(RenderDevice& device, const GameServices& services, const Links& links,
              const std::string& endpoint, const std::string& code, const std::string& build,
              const std::string& content, std::span<const PartyMember> local,
              const LevelRef& initial, const PlayOptions& options, bool autoStart = false,
              const std::filesystem::path& invitationOutput = {});
    /** `read` is false for a frame that read no controls (NativeOnlinePlay::update). */
    void update(const SessionInputs::Frame& devices, const MenuInput& menu, bool read = true);
    bool openLobby(RenderDevice& device, const GameServices& services, const Links& links,
                   const std::string& invitation, const std::string& build,
                   const std::string& content, u8 localPlayers, bool localOnly = false);
    bool select(std::span<const PartyMember> local);
    bool ready(bool value);
    bool start();
    /** The startup input delay the host took for its match from the round trip of its slowest
     * lobby link as it started, and that round trip (-1 unmeasured). */
    struct StartupDelay {
        u8 ticks = 1;
        s32 pingMs = -1;
    };
    /** The host's chosen delay; none before the host starts, and on a guest. */
    std::optional<StartupDelay> startupDelay() const;
    /** The input delay the match runs at, as the room agreed it; none outside a match. */
    std::optional<u8> inputLead() const;
    /** The host's: sets the room's rules; false for a mechanic this build does not offer. */
    bool settings(const RoomSettings& value);
    NetplayMenu::View lobby() const;
    bool playing() const;
    u64 simulatedTick() const;
    u64 confirmedTick() const;
    /** Links straight to other guests, bypassing the host for their inputs. */
    usize directLinks() const;
    bool pause(s32 device);
    /** Whether different game assets turned a player away: this guest from the room, or a
     * guest from this host's room. */
    bool assetsRefused() const;
    /** Hands back the controls of local device `device`, -1 every one, once every button on
     * it is up (NativeOnlinePlay::resume). */
    void resume(s32 device = -1);
    /** The local devices whose controls a menu holds, a bit each. */
    u32 pausedDevices() const;
    /** This machine's visits to the online Tower's shop (NativeOnlinePlay); none once the run
     * has ended. */
    bool canShop() const;
    bool openShop();
    std::span<const TowerShopLane> shopLanes() const;
    void updateShops(f64 seconds, const TowerShopVisits::Inputs& menus);
    u32 shopDevices() const;
    /** A menu covers this machine's view while the game goes on: the compass and the
     * companion arrows hide, and `line`, when there is one, takes the bottom bar while nothing
     * more pressing does. */
    void menuOver(bool over, std::string line = {});
    /** Shows `line` in the bottom bar for a few seconds, as a player dropping out is told. */
    void notify(std::string line);
    /** The seat whose input works Sumner's scroll of hints while it is open, else -1. */
    s32 hintScrollSeat() const;
    /** Whether Sumner's scroll of hints is open over this machine's view, for one of its
     * players. */
    bool hintScrollShown() const;
    /** Takes from `local`, this machine's settings as just saved, what each player may change
     * for themselves during the game; the room's rules and the language stay as agreed. */
    void followSettings(const GameConfig& local);
    bool hasCompletedProgress() const;
    bool saveCompletedProgress();
    std::optional<Vec3> cursorAim(s32 device, Vec2 cursor) const;
    bool consoleHost() const;
    bool consoleAllowed() const;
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
    /** The game, then the bottom bar's notices. */
    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height, f64 seconds,
                f32 frameBlend);
    /** The game alone, for a menu to be drawn over before the notices. */
    void renderScene(RenderDevice& device, const Mat4& projection, f32 width, f32 height,
                     f64 seconds, f32 frameBlend);
    /** The bottom bar: a stall, a drop, a resynchronisation, a menu's line; nothing while a
     * level entry covers the view. */
    void renderNotices(RenderDevice& device, const Mat4& projection, f32 width, f32 height) const;
    /** The other players' connection boxes at the window's right edge, while the game is in
     * play and no level entry covers it; drawn after the frame border, above everything. */
    void renderLinks(RenderDevice& device, Extent2D extent) const;
    /** How far the connection boxes reach in from the window's right edge, in the 384-row
     * window space; 0 while none are drawn. */
    f32 linksInset() const;
    /** The boxes' rows as last refreshed. */
    std::span<const PeerLinkPanel::Row> links() const { return m_links.rows(); }
    void close();
    const std::string& status() const { return m_status; }
    /** The figure beside each connection box's mark: the ping alone; the rollback's other
     * figures go to the log. Unknown ping reads as such. */
    static std::string networkSummary(s32 pingMs);
    /** Another machine as its connection boxes see it. */
    struct LinkPeer {
        u8 peer = 0;
        std::vector<u8> seats; ///< lowest first
        /** The round trip of the link its inputs come on straight from it, -1 while unmeasured;
         * none when they come through the host. */
        std::optional<s32> pingMs;
        std::optional<u32> originAgeUs; ///< how old its inputs are when they reach this machine
        bool quiet = false;             ///< silent long enough to count as stalled
        bool dropped = false;
    };
    /** The connection boxes in seat order: one per seat of every other machine still in the
     * game, named and coloured from `party`, with the round trip its inputs take. That is the
     * link they come straight on, or, through the host, twice their age on arrival; unknown
     * while the machine is quiet. */
    static std::vector<PeerLinkPanel::Row>
    linkRows(std::span<const LinkPeer> peers,
             std::span<const std::optional<CharacterProfile>> party);
    /** How often the boxes' figures refresh, in wall time; a peer turning quiet or dropping
     * refreshes them at once. */
    static constexpr f64 kLinkRefreshSeconds = 1;
    /** How long the quietest peer may send nothing, starving the simulation, before the host
     * drops it and play goes on; a guest leaves instead when it is the host that went quiet. */
    static constexpr f64 kStallDeadlineSeconds = 15;
    /** Seconds a stall may last before the players are told about it. */
    static constexpr f64 kStallNoticeSeconds = 1;
    /** The status shown `stalledSeconds` into a stall: nothing at first, then the wait
     * and the seconds left before the deadline. */
    static std::optional<std::string> stallNotice(f64 stalledSeconds);

private:
    bool linksShown() const;
    bool connect(RenderDevice& device, const GameServices& services, const Links& links,
                 bool localOnly, const std::string& invitation, const std::string& build,
                 const std::string& content, u8 localPlayers);
    void status(RenderDevice& device, std::string message);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::unique_ptr<Texture> m_statusTexture;
    std::string m_status;
    PeerLinkPanel m_links;
};
} // namespace gdl::game
