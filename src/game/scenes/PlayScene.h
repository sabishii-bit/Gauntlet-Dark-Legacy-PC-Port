#pragma once
#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "engine/assets/TextureSet.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"

#include "game/audio/LevelSoundscape.h"
#include "game/config/ControlProfiles.h"
#include "game/level/TriggerCues.h"
#include "game/party/PartyMotion.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/InputCommand.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/ImportedPlayAdapter.h"
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMotionAdapter.h"
#include "game/scenes/play/PlayOutputMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPassageMediator.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayRenderFacade.h"
#include "game/scenes/play/PlayRewindFacade.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayStageBuilder.h"
#include "game/scenes/play/PlayTickMediator.h"
#include "game/scenes/play/PlayTravelState.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace gdl::game {
class PlayScene {
public:
    PlayScene() = default;
    ~PlayScene() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(PlayScene);
    static constexpr s32 kPlayerCount = PlaySessionState::kPlayerCount;
    static_assert(static_cast<usize>(kPlayerCount) == PlayOptions::kSeats);
    using ConsoleCheats = game::ConsoleCheats;
    using ConsoleTravelRequest = game::ConsoleTravelRequest;
    static constexpr f32 kSpawnSpacing = PartyMotion::kStartSpacing;
    static constexpr s32 kSpawnTicks = LevelArrivalPresentation::kSpawnTicks;
    static constexpr s32 kCrystalTicks = TowerWelcome::kCrystalTicks;
    static constexpr f32 kGreetingSeconds = SumnerVisit::kGreetingSeconds;
    using Inputs = std::array<PlayInput, kPlayerCount>;
    static_assert(static_cast<usize>(kPlayerCount) == kInputSlots &&
                      static_cast<usize>(kPlayerCount) == InputCommand::kSeats,
                  "offline, seat n reads input slot n");
    static_assert(std::is_same_v<Inputs, SessionInputs::Frame>);

    using Intro = TowerWelcome::Intro;

    using Links = PlaySceneLinks;

    bool open(RenderDevice& device, const GameServices& services, LevelWorld& world,
              std::span<const PartyMember> party, const PlayOptions& options = {},
              const Links& links = {}) {
        return m_builder.open(device, services, world, party, options, links);
    }

    bool open(RenderDevice&, const GameServices&&, LevelWorld&, std::span<const PartyMember>,
              const PlayOptions& = {}, const Links& = {}) = delete;
    void close() { m_builder.close(); }
    bool isOpen() const { return m_session.open; }
    u64 loadGeneration() const { return m_session.openGeneration; }

    PlayOutcome update(f64 deltaSeconds, const Inputs& inputs);
    using RumbleOutput = PlayOutputMediator::RumbleOutput;
    using UnlockClassesOutput = PlayOutputMediator::UnlockClassesOutput;
    using OutputPayload = PlayOutputMediator::OutputPayload;
    using OutputLedger = PlayOutputMediator::OutputLedger;
    using ConsoleReply = PlayOutputMediator::ConsoleReply;
    using ConsolePlay = PlayOutputMediator::ConsolePlay;
    using RecordedStep = PlayOutputMediator::RecordedStep;
    using LocalStep = PlayOutputMediator::LocalStep;
    RecordedStep recordStep(u64 epoch, u64 tick, f64 deltaSeconds, const Inputs& inputs,
                            std::span<const ConsoleAction> actions = {});

    LocalStep step(f64 deltaSeconds, const Inputs& inputs, std::span<const ConsoleAction> actions);

    bool beginRecordedAudio(u64 epoch) { return m_output.beginRecordedAudio(epoch); }

    void endRecordedAudio() { m_output.endRecordedAudio(); }

    bool restartRecordedAudio(u64 epoch) { return m_output.restartRecordedAudio(epoch); }
    u64 recordedAudioEpoch() const { return m_output.recordedAudioEpoch(); }
    const LevelSoundscape& audio() const { return m_audio; }
    SceneSoundEvents::Result reconcileRecordedAudio(u64 firstTick,
                                                    std::span<const SceneSoundEvents::Frame> frames,
                                                    std::optional<u64> newHead = std::nullopt) {
        return m_output.reconcileRecordedAudio(firstTick, frames, newHead);
    }
    SceneSoundEvents::Result confirmRecordedAudio(u64 allSeatsThrough) {
        return m_output.confirmRecordedAudio(allSeatsThrough);
    }
    void dispatchRecordedAudio(const SceneSoundEvents::Result& result) {
        m_output.dispatchRecordedAudio(result);
    }
    void serviceRecordedAudio(f32 seconds) { m_output.serviceRecordedAudio(seconds); }

    bool dispatchOutput(const OutputLedger::Action& action) const {
        return m_output.dispatchOutput(action);
    }

    using LocalSnapshot = PlayMemento;
    bool saveLocal(LocalSnapshot& saved) const { return m_rewind.saveLocal(saved); }
    bool canRestoreLocal(const LocalSnapshot& saved) const {
        return m_rewind.canRestoreLocal(saved);
    }
    bool restoreLocal(const LocalSnapshot& saved) { return m_rewind.restoreLocal(saved); }

    bool matchesLocalControl(const LocalSnapshot& saved) const {
        return m_rewind.matchesLocalControl(saved);
    }

    PlayInput captureNativeInput(s32 player, PlayInput input) const {
        return m_dialogue.captureNativeInput(player, std::move(input));
    }

    void pauseGameplaySounds() { m_output.pauseGameplaySounds(); }

    void followSoundtrackSetting() { m_output.settleSoundtrack(false); }

    void settlePresentation();

    void holdSounds() { m_audio.holdSounds(); }
    void releaseSounds() { m_audio.releaseSounds(); }

    void suspendForImportedLevel(bool preserveImportedSpeech = false) {
        m_imported.suspendForImportedLevel(preserveImportedSpeech);
    }
    void resumeAfterImportedLevel() { m_imported.resumeAfterImportedLevel(); }

    bool recoverImportedDeparture() { return m_imported.recoverImportedDeparture(); }
    void render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth, f32 frameHeight,
                bool optionsOpen = false, f32 frameBlend = -1.0f) {
        m_rendering.render(device, frameProjection, frameWidth, frameHeight, optionsOpen,
                           frameBlend);
    }

    usize actorCount() const { return m_party.players.size(); }

    std::span<const PlayerRuntime> participants() const { return m_party.players; }

    using NativeDigestProfile = PlayRewindFacade::NativeDigestProfile;
    std::optional<NativeStateDigest::Digest>
    nativeAgreementDigest(NativeDigestProfile* profile = nullptr) {
        return m_rewind.nativeAgreementDigest(profile);
    }

    std::optional<NativeStateDigest::Digest> nativeLocalDigest(const LocalSnapshot& saved) {
        return m_rewind.nativeLocalDigest(saved);
    }

    bool nativePresentationReady() const { return m_rewind.nativePresentationReady(); }
    const LevelWorld* world() const { return m_session.world; }
    static CameraView cameraView() { return PlayCameraMediator::cameraView(); }

    bool cameraContinuous() const { return m_cameras.cameraContinuous(); }
    u32 simulationTickRate() const { return m_session.simulationTickRate(); }
    const PlayerActor* actor(s32 player) const { return m_party.actor(player); }

    const PlayerAnimator* animator(s32 player) const { return m_party.animator(player); }
    const TowerCamera& camera() const { return m_cameras.follow; }

    WorldCamera viewCamera() const { return m_cameras.viewCamera(); }

    WorldCamera simulationCamera() const { return m_cameras.simulationCamera(); }

    std::optional<Vec3> cursorAim(Vec2 cursor, const Vec3& position) const {
        return m_cameras.cursorAim(cursor, position);
    }

    const BossCamera& bossCamera() const { return m_session.sim.bossCamera; }
    bool bossCameraOn() const { return m_cameras.bossCameraOn(); }
    BossCameraSubject bossSubject() const { return m_cameras.bossSubject(); }
    const StartCamera& startCamera() const { return m_travel.arrival.camera(); }

    SoundHandle music() const { return m_audio.music(); }
    const LevelSoundscape& soundscape() const { return m_audio; }

    SoundHandle voice() const { return m_audio.voice(); }

    SoundHandle fieldSound() const { return m_audio.fieldSound(); }
    bool exitFlameOn() const { return m_audio.exitFlameOn(); }
    Intro intro() const { return m_session.sim.welcome.intro(); }

    const std::optional<LevelBeaten>& levelBeaten() const { return m_session.levelBeaten; }
    const ScrollBox& scroll() const { return m_dialogue.messages.scroll(); }
    std::optional<LevelMessages::Look> scrollLook() const { return m_dialogue.messages.look(); }
    const HintMenu& hints() const { return m_dialogue.sumnerVisit.menu(); }

    s32 hintScrollOwner() const {
        return m_dialogue.sumnerVisit.active() ? m_dialogue.sumnerVisit.owner() : -1;
    }

    bool hintScrollShown() const { return m_dialogue.hintScrollShown(); }

    const std::optional<GatewayDestination>& gatewayRequest() const {
        return m_dialogue.gatewayDeparture.destination();
    }

    std::optional<GatewayDestination> gatewayDeparture() const {
        return m_dialogue.gatewayDeparture.departed();
    }

    bool cancelGatewayDeparture() { return m_travel.cancelGatewayDeparture(); }
    const PlayerMissiles& missiles() const { return m_combat.arsenal.missiles(); }
    PlayerArsenal::SoundCapture captureWeaponSounds(PlayerArsenal::SoundObserver observer) {
        return {&m_combat.arsenal, std::move(observer)};
    }
    bool projectilesAdvanced() const { return m_session.sim.projectilesAdvanced; }
    const ExitPortals& portals() const { return m_travel.portals; }
    const LevelTransporters& transporters() const { return m_travel.transporters; }
    const PortalDeparture& departure() const { return m_travel.departure; }
    const SwitchCutscene& switchCutscene() const { return m_session.sim.switchCutscene; }
    const LevelFixtures& fixtures() const { return m_combat.fixtures; }
    const Chests& chests() const { return m_combat.fixtures.chests(); }
    const LockedGates& gates() const { return m_combat.fixtures.gates(); }
    const Traps& traps() const { return m_combat.fixtures.traps(); }
    const Breakables& barrels() const { return m_combat.fixtures.barrels(); }
    const SafeRocks& safeRocks() const { return m_combat.fixtures.safeRocks(); }
    const Rubble& rubble() const { return m_combat.fixtures.rubble(); }
    const LevelOpponents& opponents() const { return m_combat.opponents; }
    const Enemies& enemies() const { return m_combat.opponents.enemies(); }
    Enemies& enemies() { return m_combat.opponents.enemies(); }
    const Generators& generators() const { return m_combat.opponents.generators(); }
    Generators& generators() { return m_combat.opponents.generators(); }
    const PlacedEnemies& placedEnemies() const { return m_combat.opponents.placements(); }
    const Critters& critters() const { return m_combat.opponents.critters(); }
    const CritterStatues& statues() const { return m_combat.opponents.statues(); }
    Critters& critters() { return m_combat.opponents.critters(); }
    const EnemyMissiles& enemyMissiles() const { return m_combat.opponents.missiles(); }
    const Bosses& bosses() const { return m_combat.opponents.bosses(); }
    Bosses& bosses() { return m_combat.opponents.bosses(); }

    std::optional<BossView> bossView() const {
        return m_combat.opponents.bosses().present()
                   ? std::optional<BossView>(m_combat.opponents.bosses().view())
                   : std::nullopt;
    }
    const BossMeters& bossMeter() const { return m_combat.opponents.meter(); }

    const BossVictory& victory() const { return m_combat.bossSequence.victory().state(); }

    std::optional<std::filesystem::path> memberFigureDirectory(usize partyIndex) const {
        return partyIndex < m_party.players.size() && m_party.players[partyIndex].figure != nullptr
                   ? std::optional<std::filesystem::path>(
                         m_party.players[partyIndex].figure->directory())
                   : std::nullopt;
    }
    const HelpMessages& help() const { return m_hudLayer.hud.help(); }
    const PartyHud& hud() const { return m_hudLayer.hud; }
    bool cinematicBars() const { return m_travel.cinematicBars(); }

    void markSelection(const SelectionHighlight* highlight) {
        m_rendering.markSelection(highlight);
    }
    bool hudVisible() const { return !m_session.sim.gameOver.active() && !cinematicBars(); }
    const MoveStrikes& strikes() const { return m_combat.attacks.strikes(); }
    const AmbientDimmer& dimmer() const { return m_session.sim.dimmer; }

    void awardExperience(s32 player, s32 amount, bool kill = true) {
        m_party.awardExperience(player, amount, kill);
    }

    CharacterSave* liveSave(s32 player) { return m_party.liveSave(player); }

    bool pressSwitch(usize index) { return m_console.pressSwitch(index); }

    bool unlockGate(usize index) { return m_console.unlockGate(index); }
    bool lockGate(usize index) { return m_console.lockGate(index); }

    bool setChestLocked(usize index, bool locked) {
        return m_console.setChestLocked(index, locked);
    }

    void restat(s32 player) { m_party.restat(player); }

    bool relocate(const Vec3& position) { return m_cameras.relocate(position); }

    void setCheats(s32 player, const ConsoleCheats& cheats) { m_combat.setCheats(player, cheats); }
    const ConsoleCheats& cheats(s32 player) const { return m_session.cheats(player); }

    void setPartyCountOverride(std::optional<s32> count) { m_combat.setPartyCountOverride(count); }
    std::optional<s32> partyCountOverride() const { return m_session.sim.partyCountOverride; }

    s32 partyCount(s32 present) const { return m_session.partyCount(present); }
    const std::optional<ConsoleTravelRequest>& consoleTravelRequest() const {
        return m_session.sim.consoleTravel;
    }

    void setHudHidden(bool hidden) { m_hudLayer.hudHidden = hidden; }
    bool hudHidden() const { return m_hudLayer.hudHidden; }

    void setMenuOver(bool over) { m_hudLayer.menuOver = over; }
    bool menuOver() const { return m_hudLayer.menuOver; }

    void setLocalSeats(u8 mask) { m_session.localSeats = mask; }

    void setSoloCameras(bool solo) { m_session.sim.soloCameras = solo; }
    bool soloCameras() const { return m_session.sim.soloCameras; }

    void setFixedRoster(bool fixed) { m_session.sim.fixedRoster = fixed; }
    bool fixedRoster() const { return m_session.sim.fixedRoster; }

    void setLiveHints(bool live) { m_session.sim.liveHints = live; }
    bool liveHints() const { return m_session.sim.liveHints; }

    bool soloViewActive() const { return m_cameras.soloViewActive(); }

    void setViewSeat(s32 seat) { m_cameras.seats.setViewSeat(seat); }
    s32 viewSeat() const { return m_cameras.seats.viewSeat(); }
    const TowerCamera& seatCamera(s32 seat) const { return m_cameras.seatCamera(seat); }
    const CompanionArrows& companionArrows() const { return m_hudLayer.arrows; }

    void setViewOverride(const std::optional<WorldCamera>& camera) {
        m_cameras.setViewOverride(camera);
    }

    bool kill(s32 player) { return m_encounter.kill(player); }

    bool waitInTower(s32 player) { return m_motion.waitInTower(player); }

    bool noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw) {
        return m_console.noclipMove(player, offset, yaw);
    }

    std::optional<SceneSelection> pick(Vec2 cursor) { return m_rendering.pick(cursor); }

    void select(const std::optional<SceneSelection>& selection) {
        m_rendering.picking.select(selection);
    }
    const std::optional<SceneSelection>& selection() const {
        return m_rendering.picking.selection();
    }

    bool spawnObject(const LevelRef& level, std::string_view name, const Vec3& position, f32 yaw) {
        return m_console.spawnObject(level, name, position, yaw);
    }
    usize spawnedObjectCount() const { return m_console.spawned.count(); }
    const SpawnedObjects& spawnedObjects() const { return m_console.spawned; }

    ItemArchive* borrowItems(const LevelRef& level) { return m_console.borrowItems(level); }

    bool borrowOpponentSounds(const LevelInfo& source, const LevelAudioInfo* audio) {
        return m_console.borrowOpponentSounds(source, audio);
    }

    StatusBoxView status(s32 player) const { return PartyHud::status(player, m_party.players); }

    const TurboMeter* turboMeter(s32 player) const { return m_party.turboMeter(player); }

    const PlayerRuntime* runtime(s32 player) const { return m_party.runtime(player); }
    bool fallen(s32 player) const { return m_party.fallen(player); }

    void hurtPlayer(s32 player, f32 damage, HurtKind kind) {
        m_encounter.hurtPlayer(player, damage, kind);
    }

    void blast(const Vec3& position, f32 radius, f32 damage) {
        m_encounter.blast(position, radius, damage);
    }
    const TransitionScreen& transition() const { return m_travel.transition; }

    bool leaving() const { return m_session.sim.leaving; }
    bool canPause(s32 player) const { return m_travel.canPause(player); }

    bool canJoin(s32 player) const { return m_travel.canJoin(player); }

    PlayOptions reentry() const { return m_party.reentry(); }
    const GameOver& gameOver() const { return m_session.sim.gameOver; }

    const LevelRef& destination() const { return m_session.sim.destination; }
    bool secretTravel() const { return m_session.sim.secretTravel; }
    const SecretChallenge& challenge() const { return m_session.sim.challenge; }
    std::optional<ChallengeHud::Look> hourglassLook() const { return m_hudLayer.hourglassLook(); }

    void suspendForChallenge() { m_passage.suspendForChallenge(); }

    void resumeFromChallenge(std::span<const PartyMember> party) {
        m_loot.resumeFromChallenge(party);
    }

    std::vector<PartyMember> party() const { return m_party.party(); }

    std::vector<PartyMember> abandonedParty(std::span<const PartyMember> party) const {
        return m_party.abandonedParty(party);
    }

    void startGameOver() { m_tick.startGameOver(); }

    void setSaveSlot(s32 player, std::optional<usize> slot) { m_party.setSaveSlot(player, slot); }
    std::vector<LevelResults> levelResults() const { return m_party.levelResults(); }
    const EffectTrees& effects() const { return m_combat.effects; }

    const PowerupSelector& selector(s32 player) const { return m_hudLayer.hud.selector(player); }

    void browseHud(s32 seat, const SelectorInput& presses) { m_hudLayer.browseHud(seat, presses); }

    const SumnerHints& hintTexts() const { return m_dialogue.sumnerVisit.texts(); }
    const PickupHud& pickups() const { return m_hudLayer.hud.pickups(); }
    const RuneMeter& runeMeter() const { return m_session.sim.runeMeter; }
    const AmbientSounds& ambience() const { return m_audio.ambience(); }

    bool spawning() const { return m_travel.arrival.active(); }
    MissileStreak weaponStreak(const PlayerActor& actor) {
        return m_combat.arsenal.weaponStreak(actor);
    }
    std::optional<f32> weaponTextureFrame(const PlayerFigure& figure) const {
        return m_combat.arsenal.weaponTextureFrame(figure);
    }
    std::optional<PlayerArsenal::WeaponRider> weaponRider(const PlayerActor& actor,
                                                          PlayerFigure& figure) const {
        return m_combat.arsenal.weaponRider(actor, figure);
    }
    const LevelArrivalPresentation& arrival() const { return m_travel.arrival; }
    usize spawnEffectCount() const { return m_travel.arrival.effectCount(); }

    std::optional<std::filesystem::path> seatFigureDirectory(s32 seat) const {
        return m_party.seatFigureDirectory(seat);
    }

    bool weaponHeld(s32 player) const { return m_party.weaponHeld(player); }

    static std::filesystem::path costumeDirectory(const std::filesystem::path& unpackedRoot,
                                                  const CharacterSave& save);
    const SumnerFigure& sumner() const { return m_dialogue.sumner; }
    const TowerPromotion& promotion() const { return m_travel.ceremonies.promotion(); }
    const TowerRelics& towerRelics() const { return m_travel.ceremonies.relics(); }
    bool showingRelicCeremony() const { return m_travel.relicCeremonyOn(); }
    s32 familiarTier(s32 player) const { return m_party.familiarTier(player); }

private:
    RecordedStep advanceStep(u64 epoch, u64 tick, f64 deltaSeconds, const Inputs& inputs,
                             std::span<const ConsoleAction> actions, ConsolePlay play);

    TextureSet m_staticTextures;
    LevelSoundscape m_audio;
    TriggerCues m_triggerCues;
    PlaySessionState m_session;
    PlayPartyFacade m_party{m_session};
    PlayCombatFacade m_combat{m_audio, m_session, m_party};
    PlayDialogueMediator m_dialogue{m_audio, m_session, m_party};
    PlayTravelState m_travel{m_audio, m_session, m_party, m_combat, m_dialogue};
    PlayCameraMediator m_cameras{m_session, m_party, m_combat, m_travel};
    PlayOutputMediator m_output{m_audio,  m_triggerCues, m_session, m_party,
                                m_combat, m_travel,      m_cameras};
    PlayHudFacade m_hudLayer{m_audio,    m_session, m_party,  m_combat,
                             m_dialogue, m_travel,  m_cameras};
    PlayConsoleFacade m_console{m_audio, m_session, m_party, m_combat};
    PlayRenderFacade m_rendering{m_session, m_party,   m_combat,   m_dialogue,
                                 m_travel,  m_cameras, m_hudLayer, m_console};
    PlayEncounterMediator m_encounter{m_audio,  m_session, m_party,  m_combat,
                                      m_travel, m_cameras, m_output, m_hudLayer};
    PlayMotionAdapter m_motion{m_audio,  m_session, m_party,    m_combat,   m_dialogue,
                               m_travel, m_cameras, m_hudLayer, m_encounter};
    PlayPickupMediator m_loot{m_audio,    m_session, m_party,   m_combat,
                              m_dialogue, m_output,  m_hudLayer};
    ImportedPlayAdapter m_imported{m_audio,  m_session, m_party,     m_combat, m_dialogue,
                                   m_travel, m_output,  m_encounter, m_loot};
    PlayTriggerMediator m_triggers{m_audio,  m_triggerCues, m_session,   m_party,
                                   m_combat, m_dialogue,    m_travel,    m_cameras,
                                   m_output, m_hudLayer,    m_encounter, m_motion};
    PlayPassageMediator m_passage{m_audio,    m_session,   m_party,   m_combat,
                                  m_dialogue, m_travel,    m_cameras, m_output,
                                  m_hudLayer, m_encounter, m_motion,  m_imported};
    PlayTickMediator m_tick{m_audio,  m_session, m_party,    m_combat,   m_dialogue,
                            m_travel, m_cameras, m_output,   m_hudLayer, m_encounter,
                            m_motion, m_loot,    m_imported, m_triggers, m_passage};
    PlayRewindFacade m_rewind{m_audio,    m_staticTextures, m_session, m_party,    m_combat,
                              m_dialogue, m_travel,         m_cameras, m_hudLayer, m_console};
    PlayStageBuilder m_builder{m_audio,    m_staticTextures, m_session, m_party,    m_combat,
                               m_dialogue, m_travel,         m_cameras, m_output,   m_hudLayer,
                               m_console,  m_rendering,      m_loot,    m_triggers, m_rewind};
};
}
