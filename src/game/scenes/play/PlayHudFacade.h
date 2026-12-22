#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/TextureSet.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/ui/Canvas.h"

#include "game/audio/LevelSoundscape.h"
#include "game/hud/ChallengeHud.h"
#include "game/hud/CompanionArrows.h"
#include "game/hud/CompassHud.h"
#include "game/hud/DarkLegacyHudPainter.h"
#include "game/hud/HudStyleSlot.h"
#include "game/hud/HudView.h"
#include "game/hud/PartyHud.h"
#include "game/party/PartyNames.h"
#include "game/party/PickupPresentation.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHistoryProxy.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayHudFacade final : public PickupPresentation {
public:
    void connectLevel(LevelWorld* world, RenderDevice* device) {
        m_world = world;
        m_device = device;
    }
    ~PlayHudFacade() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(PlayHudFacade);
    void addCard(s32 seat, std::string_view texture) override;
    void showCount(s32 seat, std::string_view icon, s32 count, s32 total) override;
    void focusPickup(const PlayerActor& actor, s32 kind, u32 flags) override;
    void showRelics() override;

    PlayHudFacade(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                  PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                  PlayDialogueMediator& dialogueRef, PlayTravelFacade& travelRef,
                  PlayCameraFacade& camerasRef)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef) {}

    bool postHelp(s32 id, usize index, s32 number = -1);
    bool postLines(usize index, std::vector<std::string> lines);
    void advanceRuneMeter();
    std::optional<ChallengeHud::Look> hourglassLook() const;
    HudView hudView(const Mat4& clip, const Mat4& canvasProjection, f32 width, f32 height,
                    bool otherLook) const;
    void browseHud(s32 seat, const SelectorInput& presses);
    void overlay(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth, f32 frameHeight,
                 bool optionsOpen, f32 frameBlend, const Mat4& clip, const WorldCamera& camera,
                 const std::optional<ImportedDeparture>& nativeDeparture, bool hintsShown);

    struct HistoryRecord {
        bool namesHeld = false;
        void appendDigest(NativeStateDigest& digest) const { digest.value(namesHeld); }
    };
    HistoryRecord saveNames() const { return {m_names.held()}; }
    void restoreNames(HistoryRecord saved) { m_names.restoreHeld(saved.namesHeld); }
    const PartyHud& hud() const { return m_hud; }
    const auto& arrows() const { return m_arrows; }
    bool hidden() const { return m_hudHidden; }
    bool menuOver() const { return m_menuOver; }
    void setHidden(bool hidden) { m_hudHidden = hidden; }
    void setMenuOver(bool over) { m_menuOver = over; }
    void clearChallenge() {
        m_runeItem.reset();
        m_runeMeter.clear();
        m_challengeHud.clear();
    }
    void clearCompass() { m_compass.clear(); }
    void close();
    void openStyle(HudStyles* styles);
    void settleStyle();
    void admit(s32 seat) {
        m_hud.forget(seat);
        m_rosterChanged = true;
    }
    bool load(RenderDevice& device, const GameServices& services);
    void loadNames(RenderDevice& device, TextureSet& textures) {
        m_names.load(device, m_level.services().unpackedRoot, textures);
    }
    void bindIndicators(RenderDevice& device, LevelWorld& world, f32* sharedTotal) {
        m_compass.bind(device, world.powerups());
        m_hud.bindHourglass(device, world.powerups(), sharedTotal);
    }
    void bindArt(RenderDevice& device, TextureSet& textures);
    void greetParty(bool secret);
    void stepClocks(s32 ticks, f32 seconds);
    void stepNames(s32 ticks, bool held, s32 reader) {
        m_party.stepNames(m_names, ticks, held, reader);
    }
    void stepPickups(s32 ticks, f32 seconds) { m_hud.pickups().step(ticks, seconds); }
    void stepSelector(usize index, const SelectorInput& input, s32 elapsed);
    void clearHelp() { m_hud.help().clear(); }
    void updateHelp(s32 ticks) { m_hud.help().update(ticks); }
    bool postAt(s32 id, const Vec3& position) {
        return m_party.postHelp(m_hud, m_audio, id, 0, -1, position);
    }
    void drawCompass(RenderDevice& device, const Mat4& clip, const WorldCamera& camera,
                     f32 horizontalFov, f32 aspect);
    void bindChallenge();
    void stepChallenge(f32 seconds) { m_challengeHud.step(seconds); }

    auto hudHistory() { return PlayHistoryProxy{m_hud}; }

    auto challengeHudHistory() { return PlayHistoryProxy{m_challengeHud}; }

    void beginRunes(RenderDevice& device, LevelWorld& world, s32 partySize,
                    std::span<const PartyMember> party, TextureSet& textures);

    const RuneMeter& runeMeter() const { return m_runeMeter; }
    void saveControl(PlayControlState& out) const;
    void restoreControl(const PlayControlState& in);

private:
    std::vector<HudMember> hudMembers() const;
    std::string_view configuredHudStyle() const;
    LevelWorld* m_world = nullptr;
    RenderDevice* m_device = nullptr;
    RuneMeter m_runeMeter;
    std::optional<usize> m_runeItem;

    PartyHud m_hud;
    DarkLegacyHudPainter m_darkLegacyHud;
    HudStyleSlot m_hudStyle;
    CompanionArrows m_arrows;
    PartyNames m_names;
    const Texture* m_glowSheet = nullptr;
    bool m_hudHidden = false;
    bool m_menuOver = false;
    bool m_rosterChanged = false;
    HudStyles* m_styles = nullptr;
    Canvas m_canvas;
    ChallengeHud m_challengeHud;
    TextureSet m_challengeIcons;
    CompassHud m_compass;
    static constexpr std::string_view kChallengeIcons = "ITEMS/LEVELS";

    LevelSoundscape& m_audio;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayCameraFacade& m_cameras;

    void drawMechanicsHud();
    bool hudBrowsable(s32 seat) const;
};
}
