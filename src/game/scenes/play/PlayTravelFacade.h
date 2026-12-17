#pragma once
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/ExitPortals.h"
#include "game/level/LevelTransporters.h"
#include "game/party/PortalDeparture.h"
#include "game/scenes/TowerCeremonies.h"
#include "game/scenes/TransitionScreen.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHistoryProxy.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/tower/LevelArrivalPresentation.h"

namespace gdl::game {
class PlayCameraChain;
class PlayHudFacade;
class PlayTravelFacade {
public:
    PlayTravelFacade(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                     PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                     PlayDialogueMediator& dialogueRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef) {}

    bool spawning() const { return m_arrival.active(); }
    bool cinematicBars() const;
    bool canPause(s32 player) const;
    bool canJoin(s32 player) const;
    bool ceremoniesWaiting() const;
    bool importedScriptHolds() const;
    bool relicCeremonyOn() const;
    bool relicsLead() const;
    bool advanceGatewayDeparture(s32 ticks);
    bool cancelGatewayDeparture();
    bool importedOpening() const;

    struct Memento {
        TransitionScreen::State transition;
        SpeechTiming relicSpeech;
        SpeechTiming promotionSpeech;
        SoundCueToken relicCue;
        SoundCueToken promotionCue;
    };
    Memento saveTravel() const;
    void restoreSpeech(const Memento& saved);
    void restoreTransition(const Memento& saved) { m_transition.restoreLocal(saved.transition); }
    void releaseFigures() { m_ceremonies.releaseFigures(); }
    void clearCeremonies() { m_ceremonies.clearCeremonies(); }
    void clearArrival() { m_arrival.clear(); }
    void clearRoutes() {
        m_portals.clear();
        m_transporters.clear();
    }
    void clearDeparture() {
        m_transition.release();
        m_departure.clear();
    }
    void beginDeparture() { m_departure.begin(*m_session.device(), m_combat.weapons().textures); }
    void cover() { m_transition.comeUp(); }
    void uncover() { m_transition.clearAway(); }
    void advanceTransition(f32 seconds) {
        m_transition.update(seconds);
        m_ceremonies.relics().animate(seconds);
    }
    void advanceSpeech(f32 seconds) { m_ceremonies.advanceSpeech(seconds); }
    void advancePromotion(s32 ticks) { m_ceremonies.advancePromotion(ceremonyScene(), ticks); }
    void advanceRelics(s32 ticks, f32 seconds) {
        m_ceremonies.advanceRelics(ceremonyScene(), m_portals, ticks, seconds);
    }
    void captureTravel() {
        m_ceremonies.relics().capturePresentation();
        m_arrival.capturePresentation();
        m_transporters.capturePresentation();
    }
    void capturePromotion() { m_ceremonies.promotion().capturePresentation(); }
    bool promotionReady() const {
        return m_ceremonies.promotion().active() && !m_session.welcome().cutting() &&
               !relicsLead() && !importedScriptHolds();
    }
    void bindPortals(RenderDevice& device, LevelWorld& world, const GameServices& services);
    void bindTransporters(RenderDevice& device, LevelWorld& world, s32 partySize);
    void loadTransition(RenderDevice& device) {
        m_transition.load(device, m_session.services().unpackedRoot);
    }
    void advanceDeparture(s32 ticks) { m_departure.update(ticks); }
    const PortalDeparture& departure() const { return m_departure; }
    const TransitionScreen& transition() const { return m_transition; }
    const LevelArrivalPresentation& arrival() const { return m_arrival; }
    void animateArrival(f32 seconds) { m_arrival.animate(seconds); }
    void advanceArrival(s32 ticks, bool skip, const Vec3& position, const Vec3& attention) {
        m_arrival.advance(ticks, skip, position, attention);
    }
    bool takeTitleLanded() { return m_arrival.takeTitleLanded(); }
    auto& promotion() { return m_ceremonies.promotion(); }
    auto& relics() { return m_ceremonies.relics(); }
    ExitPortals& portals() { return m_portals; }
    LevelTransporters& transporters() { return m_transporters; }
    bool admitsParty(const PlayPartyFacade::Memento& saved) const {
        return m_party.admits(saved, m_ceremonies);
    }
    void restoreParty(const PlayPartyFacade::Memento& saved) {
        m_party.restoreLocal(saved, m_ceremonies);
    }
    bool registerFigures(NativeStateResources& resources) const {
        return m_ceremonies.registerRetainedFigures(resources);
    }

    auto arrivalHistory() { return PlayHistoryProxy{m_arrival}; }

    auto portalsHistory() { return PlayHistoryProxy{m_portals}; }

    auto transportersHistory() { return PlayHistoryProxy{m_transporters}; }

    auto departureHistory() { return PlayHistoryProxy{m_departure}; }

    auto promotionHistory() { return PlayHistoryProxy{m_ceremonies.promotion()}; }

    auto relicsHistory() { return PlayHistoryProxy{m_ceremonies.relics()}; }

    void openCeremonies(LevelWorld& world, const MessageTable& hudStrings);

    void beginSpawn(RenderDevice& device, const std::optional<WorldCamera>& marker, bool bossView);

    void updateTransporters(s32 ticks, f32 seconds, bool held, const PlayCameraChain& cameras,
                            PlayHudFacade& hud);

    void syncFloors() { m_transporters.syncFloors(m_session.world()->collision()); }
    void animateTransporters(f32 seconds) { m_transporters.animate(seconds); }
    void animatePortals(f32 seconds) { m_portals.animate(seconds); }
    void animatePromotion(f32 seconds) { m_ceremonies.promotion().animate(seconds); }

    void followImportedExit(ImportedLevel& imported);

private:
    TowerCeremonies::Scene ceremonyScene();
    LevelArrivalPresentation m_arrival;
    TowerCeremonies m_ceremonies;
    ExitPortals m_portals;
    LevelTransporters m_transporters;
    PortalDeparture m_departure;
    TransitionScreen m_transition;

    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
};
}
