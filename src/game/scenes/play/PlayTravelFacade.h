#pragma once
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/ExitPortals.h"
#include "game/level/LevelTransporters.h"
#include "game/level/TriggerCues.h"
#include "game/party/PortalDeparture.h"
#include "game/scenes/TowerCeremonies.h"
#include "game/scenes/TransitionScreen.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHistoryProxy.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/tower/LevelArrivalPresentation.h"

namespace gdl::game {
class PlayCameraFacade;
class PlayHudFacade;
class PlayTravelFacade {
public:
    void connectLevel(LevelWorld* world) { m_world = world; }
    PlayTravelFacade(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                     PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                     PlayDialogueMediator& dialogueRef)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef), m_combat(combatRef),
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

    struct HistoryRecord {
        TransitionScreen::State transition;
        SpeechTiming relicSpeech;
        SpeechTiming promotionSpeech;
        SoundCueToken relicCue;
        SoundCueToken promotionCue;
        s32 campaignExit = -1;
        void appendDigest(NativeStateDigest& digest) const {
            digest.values(transition, relicSpeech, promotionSpeech, relicCue, promotionCue);
            if (campaignExit >= 0) {
                digest.values(campaignExit);
            }
        }
    };
    HistoryRecord saveTravel() const;
    void restoreSpeech(const HistoryRecord& saved);
    void restoreTransition(const HistoryRecord& saved) {
        m_campaignExit = saved.campaignExit;
        m_transition.restoreLocal(saved.transition);
    }
    void releaseFigures() { m_ceremonies.releaseFigures(); }
    void clearCeremonies() { m_ceremonies.clearCeremonies(); }
    void clearArrival() { m_arrival.clear(); }
    void clearRoutes() {
        m_campaignExit = -1;
        m_portals.clear();
        m_transporters.clear();
    }
    void clearDeparture() {
        m_transition.release();
        m_departure.clear();
    }
    void beginDeparture() { m_combat.beginDeparture(m_departure); }
    void cover() { m_transition.comeUp(); }
    void uncover() { m_transition.clearAway(); }
    void advanceTransition(f32 seconds) {
        m_transition.update(seconds);
        m_ceremonies.relics().animate(seconds);
    }
    void advanceSpeech(f32 seconds) { m_ceremonies.advanceSpeech(seconds); }
    void advancePromotion(s32 ticks) { m_combat.advancePromotion(m_ceremonies, ticks); }
    void advanceRelics(s32 ticks, f32 seconds) {
        m_combat.advanceRelics(m_ceremonies, m_portals, ticks, seconds);
    }
    void captureTravel() {
        m_ceremonies.relics().capturePresentation();
        m_arrival.capturePresentation();
        m_transporters.capturePresentation();
    }
    void capturePromotion() { m_ceremonies.promotion().capturePresentation(); }
    bool promotionReady() const {
        return m_ceremonies.promotion().active() && !m_dialogue.welcome().cutting() &&
               !relicsLead() && !importedScriptHolds();
    }
    void bindPortals(RenderDevice& device, LevelWorld& world, const GameServices& services,
                     std::span<const PartyMember> party = {});
    void bindTransporters(RenderDevice& device, LevelWorld& world, s32 partySize);
    void loadTransition(RenderDevice& device) {
        m_transition.load(device, m_level.services().unpackedRoot);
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
    const TowerPromotion& promotion() const { return m_ceremonies.promotion(); }
    const TowerRelics& relics() const { return m_ceremonies.relics(); }
    std::optional<usize> advancePortals(s32 ticks, f32 seconds,
                                        std::span<const PortalVisitor> standing) {
        return m_portals.update(ticks, seconds, standing);
    }
    std::vector<s32> takeWaiting() { return m_portals.takeWaiting(); }
    void forgetVisitor(usize index) { m_portals.forgetVisitor(static_cast<s32>(index)); }
    bool takeSecretExit(usize portal);
    bool registerRoutes(NativeStateResources& resources) const {
        return m_portals.registerNativeResources(resources) &&
               m_ceremonies.relics().registerNativeResources(resources);
    }
    const ExitPortals& portals() const { return m_portals; }
    const LevelTransporters& transporters() const { return m_transporters; }
    bool admitsParty(const PlayPartyFacade::HistoryRecord& saved) const {
        return m_party.admits(saved, m_ceremonies);
    }
    void restoreParty(const PlayPartyFacade::HistoryRecord& saved) {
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

    void updateTransporters(s32 ticks, f32 seconds, bool held, const PlayCameraFacade& cameras,
                            PlayHudFacade& hud);

    void syncFloors() { m_transporters.syncFloors(m_world->collision()); }
    void animateTransporters(f32 seconds) { m_transporters.animate(seconds); }
    void animatePortals(f32 seconds) { m_portals.animate(seconds); }
    void animatePromotion(f32 seconds) { m_ceremonies.promotion().animate(seconds); }

    void followImportedExit(ImportedLevel& imported);

    void planDestination(const LevelRef& destination, s32 campaignExit = -1) {
        m_destination = destination;
        m_campaignExit = campaignExit;
    }
    s32 campaignExit() const { return m_campaignExit; }
    void depart() { m_leaving = true; }
    void cancelDeparture() {
        m_leaving = false;
        planDestination({});
    }
    void refusePortal(s32 portal) { m_refusedPortal = portal; }
    void finishChallenge() {
        planDestination(LevelRef::tower());
        m_secretTravel = true;
    }
    void resumeLevel() { m_secretTravel = false; }
    void requestTravel(const ConsoleTravelRequest& request, const PlayerActor* owner);

    const TowerWelcome& welcome() const { return m_dialogue.welcome(); }
    bool leaving() const { return m_leaving; }
    const LevelRef& destination() const { return m_destination; }
    s32 refusedPortal() const { return m_refusedPortal; }
    bool secretTravel() const { return m_secretTravel; }
    const auto& consoleTravel() const { return m_consoleTravel; }
    void clearRequest() { m_consoleTravel.reset(); }
    void resetDeparture() { m_leaving = false; }
    void clearChallenge() {
        m_secretTravel = false;
        m_challenge.clear();
    }
    void returnParty(std::span<const PartyMember> party) {
        m_party.restoreChallengeParty(party, m_secretReturnPosition);
    }
    void returnParty(std::span<const PartyMember> party, const ImportedReturn& place) {
        m_departure.clear();
        m_party.restoreImportedParty(party, place);
    }
    const SecretChallenge& challenge() const { return m_challenge; }
    bool beginChallenge(s32 index, s32 seconds, std::span<const usize> coins) {
        return m_challenge.begin(index, seconds, coins);
    }
    bool beginChallengeClock(s32 rewardClass, f32 duration, bool countOpening) {
        return m_challenge.beginClock(rewardClass, duration, countOpening);
    }
    bool collectChallengeCoin(usize item) { return m_challenge.collect(item); }
    auto stepChallenge(f32 seconds) { return m_challenge.step(seconds); }
    void holdChallenge(f32 seconds) { m_challenge.holdOpening(seconds); }
    const SwitchCutscene& switchCutscene() const { return m_switchCutscene; }
    void clearCutscene() { m_switchCutscene.clear(); }
    void advanceCutscene(s32 ticks) {
        m_switchCutscene.update(ticks, m_world->triggers().settled(m_switchCutscene.target()));
    }
    void handleTriggers(TriggerCues& cues, const TriggerCues::Events& events) {
        cues.handle(*m_world, m_audio, m_level.services().sounds, m_switchCutscene, events);
    }

    void saveControl(PlayControlState& out) const;
    void restoreControl(const PlayControlState& in);

private:
    void enterSecret(const Vec3& position) {
        m_secretTravel = true;
        m_secretReturnPosition = position;
    }
    LevelWorld* m_world = nullptr;
    LevelRef m_destination;
    s32 m_campaignExit = -1; ///< local only, identifies a particular departure, not a level
    s32 m_refusedPortal = -1;
    bool m_leaving = false;
    bool m_secretTravel = false;
    Vec3 m_secretReturnPosition{0.0f};
    std::optional<ConsoleTravelRequest> m_consoleTravel;
    SecretChallenge m_challenge;
    SwitchCutscene m_switchCutscene;

    LevelArrivalPresentation m_arrival;
    TowerCeremonies m_ceremonies;
    ExitPortals m_portals;
    LevelTransporters m_transporters;
    PortalDeparture m_departure;
    TransitionScreen m_transition;

    LevelSoundscape& m_audio;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
};
}
