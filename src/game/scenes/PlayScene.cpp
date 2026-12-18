#include "game/scenes/PlayScene.h"

#include <stdexcept>
#include <utility>

#include "engine/core/Types.h"

#include "game/scenes/ConsoleStage.h"
#include "game/scenes/play/PlayStageFacade.h"

namespace gdl::game {
PlayScene::PlayScene() : m_stage(std::make_unique<PlayStageFacade>()) {}
PlayScene::~PlayScene() = default;

std::filesystem::path PlayScene::costumeDirectory(const std::filesystem::path& unpackedRoot,
                                                  const CharacterSave& save) {
    return PlayerFigure::costumeDirectory(unpackedRoot, save);
}

PlayOutcome PlayScene::update(f64 deltaSeconds, const Inputs& inputs) {
    return step(deltaSeconds, inputs, {}).outcome;
}

void PlayScene::settlePresentation() {
    if (!m_stage->m_session.isOpen()) {
        return;
    }
    m_stage->m_output.settleSoundtrack(false);

    m_stage->m_hudLayer.settleStyle();
}

PlayScene::LocalStep PlayScene::step(f64 deltaSeconds, const Inputs& inputs,
                                     std::span<const ConsoleAction> actions) {
    if (m_stage->m_audio.recordingSounds()) {
        throw std::logic_error("Recorded scene audio requires explicit tick and output ownership");
    }
    if (m_stage->m_session.isOpen()) {
        settlePresentation();
        for (s32 seat = 0; seat < kPlayerCount; ++seat) {
            m_stage->m_hudLayer.browseHud(seat, inputs[static_cast<usize>(seat)].selector);
        }
    }

    auto recorded = advanceStep(1, 1, deltaSeconds, inputs, actions, ConsolePlay::Offline);
    if (m_stage->m_session.world() && m_stage->m_session.services().sounds &&
        m_stage->m_session.world()->imported()) {
        const Vec3 listener = m_stage->m_party.empty()
                                  ? m_stage->m_cameras.simulationCamera().position
                                  : m_stage->m_party.members().front().actor.position();
        m_stage->m_session.world()->imported()->playSounds(*m_stage->m_session.services().sounds,
                                                           listener);
        if (const auto duck = m_stage->m_session.world()->imported()->ambientMusicDuck()) {
            m_stage->m_audio.duckAmbientMusic(duck->seconds, duck->scale);
        }
    }
    for (const auto& event : recorded.journal.events) {
        const auto kind = event.policy == OutputLedger::Policy::Confirmed
                              ? OutputLedger::ActionKind::Commit
                              : OutputLedger::ActionKind::Present;
        m_stage->m_output.dispatchOutput({kind, event});
    }
    return {recorded.outcome, std::move(recorded.consoleReplies)};
}

PlayScene::RecordedStep PlayScene::recordStep(u64 epoch, u64 tick, f64 deltaSeconds,
                                              const Inputs& inputs,
                                              std::span<const ConsoleAction> actions) {
    return advanceStep(epoch, tick, deltaSeconds, inputs, actions, ConsolePlay::Shared);
}

PlayScene::RecordedStep PlayScene::advanceStep(u64 epoch, u64 tick, f64 deltaSeconds,
                                               const Inputs& inputs,
                                               std::span<const ConsoleAction> actions,
                                               ConsolePlay play) {
    return m_stage->m_output.record(epoch, tick, inputs, [&](RecordedStep& result) {
        for (const auto& action : actions) {
            ConsoleStageFacade stage(m_stage->m_session, m_stage->m_party, m_stage->m_combat,
                                     m_stage->m_console, m_stage->m_cameras, m_stage->m_encounter,
                                     play);
            result.consoleReplies.push_back({action.seat, stage.apply(action)});
        }
        m_stage->m_shop.applyOrders(epoch, tick, inputs);
        if (m_stage->m_session.consoleTravel()) {
            result.outcome = PlayOutcome::Travel;
        } else {
            m_stage->m_console.advanceConsoleFlight(deltaSeconds, inputs);
            Inputs gameplayInputs = inputs;
            for (s32 seat = 0; seat < kPlayerCount; ++seat) {
                if (m_stage->m_session.cheats(seat).noclip) {
                    gameplayInputs[static_cast<usize>(seat)] = {};
                }
            }
            result.outcome = m_stage->m_tick.advanceNative(deltaSeconds, gameplayInputs);
        }
        if (m_stage->m_session.isOpen()) {
            m_stage->m_encounter.holdHealthToLimit();

            m_stage->m_rendering.gatherLights();
        }
    });
}

bool PlayScene::open(RenderDevice& device, const GameServices& services, LevelWorld& world,
                     std::span<const PartyMember> party, const PlayOptions& options,
                     const Links& links) {
    return m_stage->open(device, services, world, party, options, links);
}

void PlayScene::close() {
    m_stage->close();
}

bool PlayScene::isOpen() const {
    return m_stage->m_session.isOpen();
}

u64 PlayScene::loadGeneration() const {
    return m_stage->m_session.generation();
}

bool PlayScene::beginRecordedAudio(u64 epoch) {
    return m_stage->m_output.beginRecordedAudio(epoch);
}

void PlayScene::endRecordedAudio() {
    m_stage->m_output.endRecordedAudio();
}

bool PlayScene::restartRecordedAudio(u64 epoch) {
    return m_stage->m_output.restartRecordedAudio(epoch);
}

u64 PlayScene::recordedAudioEpoch() const {
    return m_stage->m_output.recordedAudioEpoch();
}

const LevelSoundscape& PlayScene::audio() const {
    return m_stage->m_audio;
}

SceneSoundEvents::Result
PlayScene::reconcileRecordedAudio(u64 firstTick, std::span<const SceneSoundEvents::Frame> frames,
                                  std::optional<u64> newHead) {
    return m_stage->m_output.reconcileRecordedAudio(firstTick, frames, newHead);
}

SceneSoundEvents::Result PlayScene::confirmRecordedAudio(u64 allSeatsThrough) {
    return m_stage->m_output.confirmRecordedAudio(allSeatsThrough);
}

void PlayScene::dispatchRecordedAudio(const SceneSoundEvents::Result& result) {
    m_stage->m_output.dispatchRecordedAudio(result);
}

void PlayScene::serviceRecordedAudio(f32 seconds) {
    m_stage->m_output.serviceRecordedAudio(seconds);
}

bool PlayScene::dispatchOutput(const OutputLedger::Action& action) const {
    return m_stage->m_output.dispatchOutput(action);
}

bool PlayScene::saveLocal(LocalSnapshot& saved) const {
    return m_stage->m_rewind.saveLocal(saved);
}

bool PlayScene::canRestoreLocal(const LocalSnapshot& saved) const {
    return m_stage->m_rewind.canRestoreLocal(saved);
}

bool PlayScene::restoreLocal(const LocalSnapshot& saved) {
    return m_stage->m_rewind.restoreLocal(saved);
}

bool PlayScene::matchesLocalControl(const LocalSnapshot& saved) const {
    return m_stage->m_rewind.matchesLocalControl(saved);
}

PlayInput PlayScene::captureNativeInput(s32 player, PlayInput input) const {
    return m_stage->m_dialogue.captureNativeInput(player, std::move(input));
}

void PlayScene::pauseGameplaySounds() {
    m_stage->m_output.pauseGameplaySounds();
}

void PlayScene::followSoundtrackSetting() {
    m_stage->m_output.settleSoundtrack(false);
}

void PlayScene::holdSounds() {
    m_stage->m_audio.holdSounds();
}

void PlayScene::releaseSounds() {
    m_stage->m_audio.releaseSounds();
}

void PlayScene::holdMusic(bool held) {
    m_stage->m_audio.holdMusic(held);
}

bool PlayScene::musicHeld() const {
    return m_stage->m_audio.musicHeld();
}

void PlayScene::suspendForImportedLevel(bool preserveImportedSpeech) {
    m_stage->m_imported.suspendForImportedLevel(preserveImportedSpeech);
}

void PlayScene::resumeAfterImportedLevel() {
    m_stage->m_imported.resumeAfterImportedLevel();
}

bool PlayScene::recoverImportedDeparture() {
    return m_stage->m_imported.recoverImportedDeparture();
}

void PlayScene::render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth,
                       f32 frameHeight, bool optionsOpen, f32 frameBlend) {
    m_stage->m_rendering.render(device, frameProjection, frameWidth, frameHeight, optionsOpen,
                                frameBlend);
}

usize PlayScene::actorCount() const {
    return m_stage->m_party.size();
}

std::span<const PlayerRuntime> PlayScene::participants() const {
    return m_stage->m_party.members();
}

std::optional<NativeStateDigest::Digest>
PlayScene::nativeAgreementDigest(NativeDigestProfile* profile) {
    return m_stage->m_rewind.nativeAgreementDigest(profile);
}

std::optional<NativeStateDigest::Digest> PlayScene::nativeLocalDigest(const LocalSnapshot& saved) {
    return m_stage->m_rewind.nativeLocalDigest(saved);
}

bool PlayScene::nativePresentationReady() const {
    return m_stage->m_rewind.nativePresentationReady();
}

const LevelWorld* PlayScene::world() const {
    return m_stage->m_session.world();
}

CameraView PlayScene::cameraView() {
    return PlayCameraChain::cameraView();
}

u32 PlayScene::simulationTickRate() const {
    return m_stage->m_session.simulationTickRate();
}

const PlayerActor* PlayScene::actor(s32 player) const {
    return m_stage->m_party.actor(player);
}

const PlayerAnimator* PlayScene::animator(s32 player) const {
    return m_stage->m_party.animator(player);
}

const TowerCamera& PlayScene::camera() const {
    return m_stage->m_cameras.sharedCamera();
}

WorldCamera PlayScene::viewCamera() const {
    return m_stage->m_cameras.viewCamera();
}

WorldCamera PlayScene::simulationCamera() const {
    return m_stage->m_cameras.simulationCamera();
}

std::optional<Vec3> PlayScene::cursorAim(Vec2 cursor, const Vec3& position) const {
    return m_stage->m_cameras.cursorAim(cursor, position);
}

const BossCamera& PlayScene::bossCamera() const {
    return m_stage->m_session.bossCamera();
}

bool PlayScene::bossCameraOn() const {
    return m_stage->m_cameras.bossCameraOn();
}

BossCameraSubject PlayScene::bossSubject() const {
    return m_stage->m_cameras.bossSubject();
}

const StartCamera& PlayScene::startCamera() const {
    return m_stage->m_travel.arrival().camera();
}

SoundHandle PlayScene::music() const {
    return m_stage->m_audio.music();
}

const LevelSoundscape& PlayScene::soundscape() const {
    return m_stage->m_audio;
}

SoundHandle PlayScene::voice() const {
    return m_stage->m_audio.voice();
}

SoundHandle PlayScene::fieldSound() const {
    return m_stage->m_audio.fieldSound();
}

bool PlayScene::exitFlameOn() const {
    return m_stage->m_audio.exitFlameOn();
}

PlayScene::Intro PlayScene::intro() const {
    return m_stage->m_session.welcome().intro();
}

const std::optional<LevelBeaten>& PlayScene::levelBeaten() const {
    return m_stage->m_session.levelBeaten();
}

const ScrollBox& PlayScene::scroll() const {
    return m_stage->m_dialogue.scroll();
}

std::optional<LevelMessages::Look> PlayScene::scrollLook() const {
    return m_stage->m_dialogue.look();
}

const HintMenu& PlayScene::hints() const {
    return m_stage->m_dialogue.hintMenu();
}

s32 PlayScene::hintScrollOwner() const {
    return m_stage->m_dialogue.hintOwner();
}

bool PlayScene::hintScrollShown() const {
    return m_stage->m_dialogue.hintScrollShown();
}

const std::optional<GatewayDestination>& PlayScene::gatewayRequest() const {
    return m_stage->m_dialogue.gateway().destination();
}

std::optional<GatewayDestination> PlayScene::gatewayDeparture() const {
    return m_stage->m_dialogue.gateway().departed();
}

bool PlayScene::cancelGatewayDeparture() {
    return m_stage->m_travel.cancelGatewayDeparture();
}

const PlayerMissiles& PlayScene::missiles() const {
    return m_stage->m_combat.arsenal().missiles();
}

const ExitPortals& PlayScene::portals() const {
    return m_stage->m_travel.portals();
}

const LevelTransporters& PlayScene::transporters() const {
    return m_stage->m_travel.transporters();
}

const PortalDeparture& PlayScene::departure() const {
    return m_stage->m_travel.departure();
}

const SwitchCutscene& PlayScene::switchCutscene() const {
    return m_stage->m_session.switchCutscene();
}

const LevelFixtures& PlayScene::fixtures() const {
    return m_stage->m_combat.fixtures();
}

const Chests& PlayScene::chests() const {
    return m_stage->m_combat.fixtures().chests();
}

const LockedGates& PlayScene::gates() const {
    return m_stage->m_combat.fixtures().gates();
}

const Traps& PlayScene::traps() const {
    return m_stage->m_combat.fixtures().traps();
}

const Breakables& PlayScene::barrels() const {
    return m_stage->m_combat.fixtures().barrels();
}

const SafeRocks& PlayScene::safeRocks() const {
    return m_stage->m_combat.fixtures().safeRocks();
}

const LevelOpponents& PlayScene::opponents() const {
    return m_stage->m_combat.opponents();
}

const Enemies& PlayScene::enemies() const {
    return m_stage->m_combat.opponents().enemies();
}

Enemies& PlayScene::enemies() {
    return m_stage->m_combat.opponents().enemies();
}

const Generators& PlayScene::generators() const {
    return m_stage->m_combat.opponents().generators();
}

Generators& PlayScene::generators() {
    return m_stage->m_combat.opponents().generators();
}

const PlacedEnemies& PlayScene::placedEnemies() const {
    return m_stage->m_combat.opponents().placements();
}

const Critters& PlayScene::critters() const {
    return m_stage->m_combat.opponents().critters();
}

Critters& PlayScene::critters() {
    return m_stage->m_combat.opponents().critters();
}

const EnemyMissiles& PlayScene::enemyMissiles() const {
    return m_stage->m_combat.opponents().missiles();
}

const Bosses& PlayScene::bosses() const {
    return m_stage->m_combat.bosses();
}

Bosses& PlayScene::bosses() {
    return m_stage->m_combat.bosses();
}

std::optional<BossView> PlayScene::bossView() const {
    return m_stage->m_combat.bosses().present()
               ? std::optional<BossView>(m_stage->m_combat.bosses().view())
               : std::nullopt;
}

const BossMeters& PlayScene::bossMeter() const {
    return m_stage->m_combat.opponents().meter();
}

const BossVictory& PlayScene::victory() const {
    return m_stage->m_combat.bossSequence().victory().state();
}

std::optional<std::filesystem::path> PlayScene::memberFigureDirectory(usize partyIndex) const {
    return partyIndex < m_stage->m_party.size() &&
                   m_stage->m_party.member(partyIndex).figure != nullptr
               ? std::optional<std::filesystem::path>(
                     m_stage->m_party.member(partyIndex).figure->directory())
               : std::nullopt;
}

const HelpMessages& PlayScene::help() const {
    return m_stage->m_hudLayer.hud().help();
}

const PartyHud& PlayScene::hud() const {
    return m_stage->m_hudLayer.hud();
}

bool PlayScene::cinematicBars() const {
    return m_stage->m_travel.cinematicBars();
}

bool PlayScene::hudVisible() const {
    return !m_stage->m_session.gameOver().active() && !cinematicBars();
}

const MoveStrikes& PlayScene::strikes() const {
    return m_stage->m_combat.attacks().strikes();
}

const AmbientDimmer& PlayScene::dimmer() const {
    return m_stage->m_session.dimmer();
}

void PlayScene::awardExperience(s32 player, s32 amount, bool kill) {
    m_stage->m_party.awardExperience(player, amount, kill);
}

CharacterSave* PlayScene::liveSave(s32 player) {
    return m_stage->m_party.liveSave(player);
}

void PlayScene::restat(s32 player) {
    m_stage->m_party.restat(player);
}

bool PlayScene::relocate(const Vec3& position) {
    return m_stage->m_cameras.relocate(position);
}

void PlayScene::setCheats(s32 player, const ConsoleCheats& cheats) {
    m_stage->m_combat.setCheats(player, cheats);
}

const PlayScene::ConsoleCheats& PlayScene::cheats(s32 player) const {
    return m_stage->m_session.cheats(player);
}

void PlayScene::setPartyCountOverride(std::optional<s32> count) {
    m_stage->m_combat.setPartyCountOverride(count);
}

std::optional<s32> PlayScene::partyCountOverride() const {
    return m_stage->m_session.partyCountOverride();
}

s32 PlayScene::partyCount(s32 present) const {
    return m_stage->m_session.partyCount(present);
}

const std::optional<ConsoleTravelRequest>& PlayScene::consoleTravelRequest() const {
    return m_stage->m_session.consoleTravel();
}

void PlayScene::setHudHidden(bool hidden) {
    m_stage->m_hudLayer.setHidden(hidden);
}

bool PlayScene::hudHidden() const {
    return m_stage->m_hudLayer.hidden();
}

void PlayScene::setMenuOver(bool over) {
    m_stage->m_hudLayer.setMenuOver(over);
}

bool PlayScene::menuOver() const {
    return m_stage->m_hudLayer.menuOver();
}

void PlayScene::setLocalSeats(u8 mask) {
    m_stage->m_session.setLocalSeats(mask);
}

void PlayScene::setSoloCameras(bool solo) {
    m_stage->m_session.setSoloCameras(solo);
}

bool PlayScene::soloCameras() const {
    return m_stage->m_session.soloCameras();
}

void PlayScene::setFixedRoster(bool fixed) {
    m_stage->m_session.setFixedRoster(fixed);
}

void PlayScene::setLiveHints(bool live) {
    m_stage->m_session.setLiveHints(live);
}

void PlayScene::setTowerShop(ShopCatalog catalog) {
    m_stage->m_shop.setCatalog(std::move(catalog));
}

const ShopCatalog* PlayScene::towerShop() const {
    return m_stage->m_shop.catalog();
}

bool PlayScene::takesShopOrders(s32 seat) const {
    return m_stage->m_shop.takesOrders(seat);
}

const ClassStats* PlayScene::classStats(s32 character) const {
    return m_stage->m_shop.classStats(character);
}

void PlayScene::setViewSeat(s32 seat) {
    m_stage->m_cameras.setViewSeat(seat);
}

s32 PlayScene::viewSeat() const {
    return m_stage->m_cameras.viewSeat();
}

const CompanionArrows& PlayScene::companionArrows() const {
    return m_stage->m_hudLayer.arrows();
}

void PlayScene::setViewOverride(const std::optional<WorldCamera>& camera) {
    m_stage->m_cameras.setViewOverride(camera);
}

bool PlayScene::kill(s32 player) {
    return m_stage->m_encounter.kill(player);
}

bool PlayScene::waitInTower(s32 player) {
    return m_stage->m_motion.waitInTower(player);
}

bool PlayScene::noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw) {
    return m_stage->m_console.noclipMove(player, offset, yaw);
}

std::optional<SceneSelection> PlayScene::pick(Vec2 cursor) {
    return m_stage->m_rendering.pick(cursor);
}

void PlayScene::select(const std::optional<SceneSelection>& selection) {
    m_stage->m_rendering.select(selection);
}

const std::optional<SceneSelection>& PlayScene::selection() const {
    return m_stage->m_rendering.selection();
}

bool PlayScene::spawnObject(const LevelRef& level, std::string_view name, const Vec3& position,
                            f32 yaw) {
    return m_stage->m_console.spawnObject(level, name, position, yaw);
}

usize PlayScene::spawnedObjectCount() const {
    return m_stage->m_console.objects().count();
}

const SpawnedObjects& PlayScene::spawnedObjects() const {
    return m_stage->m_console.objects();
}

ItemArchive* PlayScene::borrowItems(const LevelRef& level) {
    return m_stage->m_console.borrowItems(level);
}

bool PlayScene::borrowOpponentSounds(const LevelInfo& source, const LevelAudioInfo* audio) {
    return m_stage->m_console.borrowOpponentSounds(source, audio);
}

StatusBoxView PlayScene::status(s32 player) const {
    return PartyHud::status(player, m_stage->m_party.members());
}

const TurboMeter* PlayScene::turboMeter(s32 player) const {
    return m_stage->m_party.turboMeter(player);
}

const PlayerRuntime* PlayScene::runtime(s32 player) const {
    return m_stage->m_party.runtime(player);
}

bool PlayScene::fallen(s32 player) const {
    return m_stage->m_party.fallen(player);
}

void PlayScene::hurtPlayer(s32 player, f32 damage, HurtKind kind) {
    m_stage->m_encounter.hurtPlayer(player, damage, kind);
}

void PlayScene::blast(const Vec3& position, f32 radius, f32 damage) {
    m_stage->m_encounter.blast(position, radius, damage);
}

const TransitionScreen& PlayScene::transition() const {
    return m_stage->m_travel.transition();
}

bool PlayScene::leaving() const {
    return m_stage->m_session.leaving();
}

bool PlayScene::canPause(s32 player) const {
    return m_stage->m_travel.canPause(player);
}

bool PlayScene::canJoin(s32 player) const {
    return m_stage->m_travel.canJoin(player);
}

PlayOptions PlayScene::reentry() const {
    return m_stage->m_party.reentry();
}

const GameOver& PlayScene::gameOver() const {
    return m_stage->m_session.gameOver();
}

const LevelRef& PlayScene::destination() const {
    return m_stage->m_session.destination();
}

bool PlayScene::secretTravel() const {
    return m_stage->m_session.secretTravel();
}

const SecretChallenge& PlayScene::challenge() const {
    return m_stage->m_session.challenge();
}

void PlayScene::suspendForChallenge() {
    m_stage->m_passage.suspendForChallenge();
}

void PlayScene::resumeFromChallenge(std::span<const PartyMember> party) {
    m_stage->m_loot.resumeFromChallenge(party);
}

std::vector<PartyMember> PlayScene::party() const {
    return m_stage->m_party.party();
}

std::vector<PartyMember> PlayScene::abandonedParty(std::span<const PartyMember> party) const {
    return m_stage->m_party.abandonedParty(party);
}

void PlayScene::startGameOver() {
    m_stage->m_tick.startGameOver();
}

void PlayScene::setSaveSlot(s32 player, std::optional<usize> slot) {
    m_stage->m_party.setSaveSlot(player, slot);
}

std::vector<LevelResults> PlayScene::levelResults() const {
    return m_stage->m_party.levelResults();
}

const EffectTrees& PlayScene::effects() const {
    return m_stage->m_combat.effects();
}

const PowerupSelector& PlayScene::selector(s32 player) const {
    return m_stage->m_hudLayer.hud().selector(player);
}

void PlayScene::browseHud(s32 seat, const SelectorInput& presses) {
    m_stage->m_hudLayer.browseHud(seat, presses);
}

const PickupHud& PlayScene::pickups() const {
    return m_stage->m_hudLayer.hud().pickups();
}

const RuneMeter& PlayScene::runeMeter() const {
    return m_stage->m_session.runeMeter();
}

const AmbientSounds& PlayScene::ambience() const {
    return m_stage->m_audio.ambience();
}

bool PlayScene::spawning() const {
    return m_stage->m_travel.arrival().active();
}

usize PlayScene::spawnEffectCount() const {
    return m_stage->m_travel.arrival().effectCount();
}

std::optional<std::filesystem::path> PlayScene::seatFigureDirectory(s32 seat) const {
    return m_stage->m_party.seatFigureDirectory(seat);
}

bool PlayScene::weaponHeld(s32 player) const {
    return m_stage->m_party.weaponHeld(player);
}

const SumnerFigure& PlayScene::sumner() const {
    return m_stage->m_dialogue.sumner();
}

const TowerPromotion& PlayScene::promotion() const {
    return m_stage->m_travel.promotion();
}

const TowerRelics& PlayScene::towerRelics() const {
    return m_stage->m_travel.relics();
}

bool PlayScene::showingRelicCeremony() const {
    return m_stage->m_travel.relicCeremonyOn();
}

s32 PlayScene::familiarTier(s32 player) const {
    return m_stage->m_party.familiarTier(player);
}

PlayConsoleFacade& PlayScene::console() {
    return m_stage->m_console;
}
}
