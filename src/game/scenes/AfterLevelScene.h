#pragma once
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/BitmapFont.h"
#include "engine/assets/MessageTable.h"
#include "engine/assets/ShopCatalog.h"
#include "engine/assets/SoundSet.h"
#include "engine/assets/TextureSet.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/TextPainter.h"

#include "game/audio/SpeechTiming.h"
#include "game/characters/ClassData.h"
#include "game/characters/Party.h"
#include "game/context/GameServices.h"
#include "game/hud/StatusBox.h"
#include "game/party/PlayInput.h"
#include "game/shop/ShopLook.h"
#include "game/shop/ShopSession.h"
#include "game/shop/ShopSounds.h"
#include "game/widgets/PointerTargets.h"

namespace gdl::game {
/** A purchase or sale a seat made on the live screen, as the order that makes it in the room. */
struct LiveShopTrade {
    s32 seat = 0;
    ShopOrder order;
    bool operator==(const LiveShopTrade&) const = default;
};
/** Presentation and sound for the tally/shop; ShopSession owns transactions and flow. The
 * screen is drawn in Dark Legacy's own look, or in the look the settings choose among those
 * the services' ShopStyles offer: that one draws every frame until it throws, when it is let
 * go and Dark Legacy's draws on. A chosen look's own game may be heard in place of Dark
 * Legacy's sounds; either way the catalog and the timing are these. */
class AfterLevelScene {
public:
    AfterLevelScene() = default;
    ~AfterLevelScene() = default;
    /** What it lends a look points back at it: the screen stays where it was made. */
    AfterLevelScene(const AfterLevelScene&) = delete;
    AfterLevelScene& operator=(const AfterLevelScene&) = delete;
    /** The screen keeps reading `services`, which must outlive it. `worldGame` is the look id
     * of the world whose own music the caller holds under the screen; empty for none. */
    bool open(RenderDevice& device, const GameServices& services,
              std::span<const PartyMember> party, std::span<const LevelResults> results,
              const std::array<s32, 3>& maxima, std::string_view levelName,
              ShopVisit visit = ShopVisit::Level, bool bossLevel = false,
              std::string_view worldGame = {});
    /** The screen keeps the services it is opened with, so they may not be a temporary. */
    bool open(RenderDevice&, const GameServices&&, std::span<const PartyMember>,
              std::span<const LevelResults>, const std::array<s32, 3>&, std::string_view,
              ShopVisit = ShopVisit::Level, bool = false, std::string_view = {}) = delete;
    /** Opens the online Tower's shop screen with no visit yet, for this machine's `local`
     * members by seat and the room's `catalog`: all a visit draws or plays is loaded now. */
    bool openLive(RenderDevice& device, const GameServices& services,
                  std::span<const PartyMember> local, ShopCatalog catalog,
                  std::string_view levelName);
    bool openLive(RenderDevice&, const GameServices&&, std::span<const PartyMember>, ShopCatalog,
                  std::string_view) = delete;
    /** Starts a visit of the live screen, a fallen member's lane done from the start and each
     * seat read from input slot `inputSlots[seat]`. */
    bool beginVisit(std::span<const PartyMember> members, const std::array<s32, 4>& inputSlots);
    void followLive(s32 seat, const CharacterSave& save);
    void holdTrades(s32 seat, bool held);
    /** The purchases and sales of the visit's updates since last taken. */
    std::vector<LiveShopTrade> takeLiveTrades();
    /** Ends the visit and what it plays; the screen stays open for the next. */
    void endVisit();
    /** Between visits, opens the look the settings choose once they choose another. */
    void settleLook();
    bool visiting() const { return m_visiting; }
    SoundHandle music() const { return m_music; }
    void close();
    bool isOpen() const { return m_open; }
    /** True once every lane is done and its effects' simulation-time durations have elapsed. */
    bool update(f64 seconds, const ShopSession::Inputs& inputs,
                const std::array<s32, 4>* potions = nullptr,
                ShopSession::Inputs* accepted = nullptr, bool committed = false);
    /** Seat `seat`'s own presses, read from input slot `inputSlot`'s devices, as its shop takes
     * them while it shops: the sell and exit buttons; in another look than Dark Legacy's, trades
     * on the row that look shows at rest, dropped while its rows move, and in one that trades
     * sideways right and left as a buy and a sale in place: the menus' right and left and the
     * player's own walking right and left, but for a key or button its menus or shop give
     * another meaning. Only this peer's own reading is taken so: an online step was its
     * peer's. */
    MenuInput captureLocalInput(s32 seat, MenuInput input, s32 inputSlot) const;
    /** Translate this peer's mouse into an authenticated row request, without buying locally. */
    std::optional<usize> captureOnlinePointer(s32 seat, MenuInput& input);
    bool focusOnline(s32 seat, usize row);
    /** Ends a seat's lane for a player who dropped out of the online game. */
    bool abandonLane(s32 seat);
    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height);
    const ShopSession& session() const { return m_session; }
    /** The look drawing the screen besides Dark Legacy's own, by id; empty for none. */
    std::string_view lookId() const {
        return m_look != nullptr ? m_look->id() : std::string_view{};
    }
    /** Whether the music of the world the screen was opened from is to play on under it, as
     * the chosen look's own game has it. */
    bool keepsWorldMusic() const {
        return m_lookSounds != nullptr && m_lookSounds->keepsWorldMusic();
    }
    /** The sounds the last update asked for, by Dark Legacy's names, whether or not audio is on
     * and whatever the look's own game is heard saying in their place. */
    const std::vector<std::string>& lastSounds() const { return m_lastSounds; }
    /** While a backlog of online steps is caught up, only the newest steps' menu cues are
     * heard. Level-up announcements always are, each waiting for the one before, so a backlog
     * says them in turn. Every cue keeps its timing: the shop ends on the same step anywhere. */
    void setCuesHeard(bool heard) { m_cuesHeard = heard; }

private:
    struct Effect {
        SoundHandle handle = kNoSound;
        SpeechTiming timing;
    };
    static constexpr std::array<s32, 4> kOwnInputSlots{0, 1, 2, 3};
    using PointerAction = ShopPointerAction;
    using ShopControl = ShopPointerControl;
    /** The part of the screen `lane`'s controls answer in: in Dark Legacy's look its column
     * above the status boxes, in another's what that look says. */
    Rect laneArea(const ShopLane& lane) const;
    /** What the screen lends another look: its own pictures, lettering and words. */
    class Lender final : public DarkLegacyShopArt {
    public:
        explicit Lender(AfterLevelScene& scene) : m_scene(scene) {}
        const Texture* art(std::string_view name) override { return m_scene.texture(name); }
        const TextPainter& lettering() const override { return m_scene.m_text; }
        std::string_view words(std::string_view id) const override { return m_scene.text(id); }

    private:
        AfterLevelScene& m_scene;
    };
    bool loadBanks(const GameServices& services, ClassDataSet& classes);
    void predecode(const ShopCatalog& catalog, std::span<const PartyMember> members);
    void resetScroll();
    void loadCommon();
    void loadMusicBank(std::string_view levelName);
    void startMusic();
    void stopScreenSounds();
    void releaseLookSounds();
    ShopSoundsSetup liveSetup() const;
    void noteLiveTrades();
    /** Opens the look the settings choose, if an expansion offers it, and what its own game
     * is heard saying when audio is on. */
    void openLook(const ShopSoundsSetup& setup);
    /** The chosen look's answer for a sound, Dark Legacy's own when it has none or fails. */
    template <class Ask> std::optional<SoundHandle> askLookSounds(Ask ask);
    /** Draws the frame in the chosen look; false, the look let go, once it throws. */
    bool drawLook(RenderDevice& device);
    /** Frees a look let go, once the device has drawn its last frame. */
    void releaseLook();
    /** Whether Dark Legacy's list of `lane` is still scrolling to its cursor: a trade pressed on
     * a screen that shows that list waits for it to stop (do_shopping). */
    bool listScrolling(const ShopLane& lane) const;
    /** Whether a trade this peer presses for `lane` now waits for the list this peer shows:
     * Dark Legacy's while it scrolls, or the look's own while its rows move. */
    bool tradeWaits(const ShopLane& lane) const;
    /** `waiting`: per seat, whether a trade the mouse asks for waits for the list. */
    void pointerInput(ShopSession::Inputs& inputs, const std::array<bool, 4>& waiting,
                      std::array<s32, 4>* focus = nullptr, s32 onlyPlayer = -1);
    bool pointerHovered(const ShopLane& lane, PointerAction action, usize row = 0) const;
    void drawContinue(const ShopLane& lane, s32 y);
    std::string_view text(std::string_view id) const;
    const Texture* texture(std::string_view name);
    void drawLane(const ShopLane& lane);
    void drawTally(const ShopLane& lane, s32 x);
    void drawStats(const ShopLane& lane, s32 x);
    void drawFinalStats(const ShopLane& lane, s32 x);
    void drawMagicLine(const ShopLane& lane, s32 x);
    void drawShop(const ShopLane& lane, s32 x);
    void drawInventory(const ShopLane& lane, s32 x);
    /** Text in `color` with the purple glow under it when `glow`, steady while `hovered`. */
    void line(s32 x, s32 y, std::string_view value, f32 scale, Color color = Color::white(),
              bool glow = false, bool hovered = false);
    void image(std::string_view name, s32 x, s32 y, Color color = Color::white());
    void drawBackground(s32 player);
    void drawFrame(std::string_view name, s32 x, s32 y);
    void drawLaneBackdrop(const ShopLane& lane);
    void drawPile(usize pile, s32 x, f32 height);
    std::string_view rank(const ShopLane& lane) const;
    void loadVoices(std::span<const PartyMember> party);
    void playCue(const ShopEvent& event);
    void announceLevel(s32 player);
    /** Keeps a handle the look's sounds gave, to be stopped as the screen closes. */
    void keepLookSound(std::optional<SoundHandle> handle);
    /** Admits a native duration regardless of optional playback, preserving phrase order. */
    Effect effect(SoundSet& bank, std::string_view name, bool heard = true);
    Effect effect(SoundSet& bank, std::string_view name, const Effect& after, bool heard = true);
    void advanceEffects(f64 seconds);
    void updateTallySound();
    bool m_open = false;
    bool m_bossLevel = false; ///< the level the results are for was a boss's
    const GameServices* m_services = &GameServices::none(); ///< the game's, from open on
    RenderDevice* m_device = nullptr;
    ShopSession m_session;
    TextureSet m_select;
    TextureSet m_inventory;
    TextureSet m_static;
    BitmapFont m_font;
    TextPainter m_text;
    MessageTable m_titles;
    const Texture* m_glow = nullptr;
    std::array<f32, 4> m_scroll{};
    std::array<s32, 4> m_scrollSpeed{};
    Mat4 m_pointerTransform{1};
    PointerTargets<ShopControl> m_pointerTargets; ///< laid out as the lanes are drawn
    std::array<std::optional<ShopControl>, 4> m_hoverTargets;
    std::array<std::optional<Vec2>, 4> m_lastPointer;
    f64 m_time = 0;
    f64 m_frameTime = 0;
    f64 m_elapsed = 0; ///< since the screen opened, for a look's own animation
    StatusBoxPainter m_boxes;
    Canvas m_canvas;
    Lender m_lender{*this};
    std::unique_ptr<ShopLook> m_look;        ///< the chosen look, while it draws
    std::unique_ptr<ShopLook> m_retiredLook; ///< one that threw, until it can be freed
    std::vector<ShopEvent> m_lookEvents;     ///< the cues since the look last drew
    SoundSet m_musicBank;
    SoundSet m_common;
    SoundSet m_narrator;              ///< VOICE1
    SoundSet m_narratorSecond;        ///< VOICE2
    std::array<SoundSet, 4> m_voices; ///< each player's class bank, for its name
    /** What the chosen look's own game is heard saying, apart from the look: it outlives one
     * that throws. Stopped after the handles it gave, before the banks go. */
    std::unique_ptr<ShopSounds> m_lookSounds;
    SoundHandle m_music = kNoSound;
    SoundHandle m_tallySound = kNoSound;
    std::optional<u32> m_tallyCue;
    bool m_tallySilent = false; ///< the look's game counts the tally without the shared loop
    std::vector<SpeechTiming> m_effects;
    /** The tail of the last "has gained a level": the next one is said after it. */
    Effect m_announcement;
    std::vector<SoundHandle> m_outputEffects; ///< stopped before their borrowed banks are replaced
    std::vector<std::string> m_lastSounds;
    bool m_cuesHeard = true;
    std::array<s32, 4> m_inputSlots = kOwnInputSlots;
    std::array<bool, 4> m_tradesHeld{};
    std::optional<u32> m_musicCue;
    bool m_live = false;
    bool m_visiting = false;
    ClassDataSet m_classes;
    ShopCatalog m_liveCatalog;
    std::string m_liveLevelName;
    std::vector<PartyMember> m_liveMembers;
    std::string m_lookTried;
    std::vector<LiveShopTrade> m_liveTrades;
};
} // namespace gdl::game
