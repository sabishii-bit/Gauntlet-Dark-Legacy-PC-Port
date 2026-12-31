#include "game/scenes/PlayScene.h"

#include <array>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "engine/assets/TextureSet.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/addons/play/PlacementReport.h"
#include "game/audio/LevelSoundscape.h"
#include "game/level/TriggerCues.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PlacementLineAdapter.h"
#include "game/scenes/PlacementLineCommand.h"
#include "game/scenes/play/ImportedPlayMediator.h"
#include "game/scenes/play/PlayArrivalMediator.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayMementoOriginator.h"
#include "game/scenes/play/PlayMotionMediator.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayPortalMediator.h"
#include "game/scenes/play/PlayRenderFacade.h"
#include "game/scenes/play/PlayShopFacade.h"
#include "game/scenes/play/PlayTickContext.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace gdl::game {
PlayScene::PlayScene()
    : m_staticTextures(std::make_unique<TextureSet>()),
      m_audio(std::make_unique<LevelSoundscape>()), m_triggerCues(std::make_unique<TriggerCues>()),
      m_level(std::make_unique<PlayLevelContext>()),
      m_party(std::make_unique<PlayPartyFacade>(*m_level)),
      m_combat(std::make_unique<PlayCombatFacade>(*m_audio, *m_level, *m_party)),
      m_dialogue(std::make_unique<PlayDialogueMediator>(*m_audio, *m_level, *m_party)),
      m_travel(
          std::make_unique<PlayTravelFacade>(*m_audio, *m_level, *m_party, *m_combat, *m_dialogue)),
      m_cameras(std::make_unique<PlayCameraFacade>(*m_party, *m_combat, *m_travel)),
      m_output(std::make_unique<PlayOutputFacade>(*m_audio, *m_triggerCues, *m_level, *m_party,
                                                  *m_combat, *m_travel, *m_cameras)),
      m_shop(std::make_unique<PlayShopFacade>(*m_level, *m_party, *m_output)),
      m_hudLayer(std::make_unique<PlayHudFacade>(*m_audio, *m_level, *m_party, *m_combat,
                                                 *m_dialogue, *m_travel, *m_cameras)),
      m_console(std::make_unique<PlayConsoleFacade>(*m_audio, *m_level, *m_party, *m_combat)),
      m_rendering(std::make_unique<PlayRenderFacade>(*m_level, *m_party, *m_combat, *m_dialogue,
                                                     *m_travel, *m_cameras, *m_hudLayer,
                                                     *m_console)),
      m_encounter(std::make_unique<PlayEncounterMediator>(
          *m_audio, *m_level, *m_party, *m_combat, *m_travel, *m_cameras, *m_output, *m_hudLayer)),
      m_motion(std::make_unique<PlayMotionMediator>(*m_audio, *m_level, *m_party, *m_combat,
                                                    *m_dialogue, *m_cameras, *m_hudLayer,
                                                    *m_encounter)),
      m_loot(std::make_unique<PlayPickupMediator>(*m_audio, *m_level, *m_party, *m_combat,
                                                  *m_dialogue, *m_output, *m_hudLayer, *m_travel)),
      m_imported(std::make_unique<ImportedPlayMediator>(*m_level, *m_party, *m_dialogue, *m_travel,
                                                        *m_output, *m_encounter, *m_loot)),
      m_triggers(std::make_unique<PlayTriggerMediator>(*m_triggerCues, *m_party, *m_combat,
                                                       *m_dialogue, *m_travel, *m_hudLayer)),
      m_passage(std::make_unique<PlayPortalMediator>(*m_audio, *m_level, *m_party, *m_travel,
                                                     *m_cameras, *m_output, *m_hudLayer,
                                                     *m_encounter)),
      m_tick(std::make_unique<PlayTickContext>(
          *m_audio, *m_level, *m_party, *m_combat, *m_dialogue, *m_travel, *m_cameras, *m_output,
          *m_hudLayer, *m_motion, *m_encounter, *m_triggers, *m_imported, *m_loot, *m_passage)),
      m_originator(std::make_unique<PlayMementoOriginator>(
          *m_audio, *m_staticTextures, *m_level, *m_party, *m_combat, *m_dialogue, *m_travel,
          *m_cameras, *m_hudLayer, *m_console, *m_shop)),
      m_arrivals(std::make_unique<PlayArrivalMediator>(*m_level, *m_party, *m_combat, *m_console,
                                                       *m_cameras, *m_encounter, *m_travel)) {}
PlayScene::~PlayScene() = default;

std::filesystem::path PlayScene::costumeDirectory(const std::filesystem::path& unpackedRoot,
                                                  const CharacterSave& save) {
    return PlayerFigure::costumeDirectory(unpackedRoot, save);
}

PlayOutcome PlayScene::update(f64 deltaSeconds, const Inputs& inputs) {
    return step(deltaSeconds, inputs, {}).outcome;
}

void PlayScene::settlePresentation() {
    if (!m_level->isOpen()) {
        return;
    }
    m_output->settleSoundtrack(false);

    m_hudLayer->settleStyle();
}

PlayScene::LocalStep PlayScene::step(f64 deltaSeconds, const Inputs& inputs,
                                     std::span<const ConsoleAction> actions) {
    if (m_audio->recordingSounds()) {
        throw std::logic_error("Recorded scene audio requires explicit tick and output ownership");
    }
    if (m_level->isOpen()) {
        settlePresentation();
        for (s32 seat = 0; seat < kPlayerCount; ++seat) {
            m_hudLayer->browseHud(seat, inputs[static_cast<usize>(seat)].selector);
        }
    }

    std::vector<ConsoleAction> withArrival;
    if (auto arrival = m_arrivals->offerLine()) {
        withArrival.assign(actions.begin(), actions.end());
        withArrival.push_back(*std::move(arrival));
        actions = withArrival;
    }

    auto recorded = advanceStep(1, 1, deltaSeconds, inputs, actions, ConsolePlay::Offline);
    m_arrivals->settleStep(recorded.placementReports, deltaSeconds);
    m_output->playImportedSounds();
    for (const auto& event : recorded.journal.events) {
        const auto kind = event.policy == OutputLedger::Policy::Confirmed
                              ? OutputLedger::ActionKind::Commit
                              : OutputLedger::ActionKind::Present;
        m_output->dispatchOutput({kind, event});
    }
    return {recorded.outcome, std::move(recorded.consoleReplies),
            std::move(recorded.placementReports)};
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
    return m_output->record(epoch, tick, inputs, [&](RecordedStep& result) {
        for (const auto& action : actions) {
            ConsoleStageFacade stage(*m_level, *m_party, *m_combat, *m_console, *m_cameras,
                                     *m_encounter, *m_travel, play, m_dialogue->gateways());
            const auto line =
                play == ConsolePlay::Offline ? PlacementLineAdapter::read(action) : std::nullopt;
            if (!line) {
                result.consoleReplies.push_back({action.seat, stage.apply(action)});
            } else if (result.placementReports.empty()) {
                result.placementReports.push_back(PlacementLineCommand(stage).execute(*line));
            } else {
                result.placementReports.push_back(
                    {.word = PlacementWord::Lane, .origin = line->origin});
            }
        }
        m_shop->applyOrders(epoch, tick, inputs);
        if (m_travel->consoleTravel()) {
            result.outcome = PlayOutcome::Travel;
        } else {
            m_console->advanceConsoleFlight(deltaSeconds, inputs);
            Inputs gameplayInputs = inputs;
            m_dialogue->filterDismissal(gameplayInputs);
            for (s32 seat = 0; seat < kPlayerCount; ++seat) {
                if (m_party->cheats(seat).noclip) {
                    gameplayInputs[static_cast<usize>(seat)] = {};
                }
            }
            result.outcome = m_tick->advanceNative(deltaSeconds, gameplayInputs);
        }
        if (m_level->isOpen()) {
            m_encounter->holdHealthToLimit();

            m_rendering->gatherLights();
        }
    });
}

namespace {
constexpr std::string_view kTempleLight = "L1XPLIGHTRAY01";
constexpr std::string_view kClassDataDirectory = "pdata";
}

bool PlayScene::open(RenderDevice& device, const GameServices& services, LevelWorld& world,
                     std::span<const PartyMember> party, const PlayOptions& options,
                     const PlaySceneLinks& links) {
    close();
    m_level->bindServices(services);
    m_output->bindReceivers(links.haptics, links.unlocks, links.soundtracks);
    m_dialogue->bindGateways(links.gateways);
    m_combat->openMechanics(services, world.isTower());
    m_party->overridePartyCount(options.partyCount);
    connectLevel(&world, &device);

    if ((!world.built() || world.isTower()) && !world.load(device, services.unpackedRoot)) {
        return false;
    }
    if (!m_hudLayer->load(device, services)) {
        return false;
    }
    m_party->loadClasses(services.unpackedRoot / kClassDataDirectory);
    m_audio->open(services.unpackedRoot, services.sounds, world.audio(),
                  world.ref().name.empty() ? 'L' : world.ref().name.front(),
                  world.level() != nullptr && world.level()->bossType >= 0);
    m_dialogue->loadMessages(device, *m_staticTextures);
    if (auto* imported = world.imported()) {
        m_audio->bindAnnouncements([imported](auto lines, auto subject) {
            return imported->gameplayAnnouncement(lines, subject);
        });
    }
    m_hudLayer->loadNames(device, *m_staticTextures);
    m_combat->loadWeapons();
    m_rendering->loadSkins(device, world.powerups());
    m_hudLayer->bindIndicators(device, world, links.stopTimeTotal);
    m_combat->bindTextures(world, *m_staticTextures);
    m_hudLayer->bindArt(device, *m_staticTextures);
    m_dialogue->loadGuide(device, *m_staticTextures, world);
    bindLevel(device, world, services, party);
    m_party->spawnParty(party, options);
    m_hudLayer->greetParty(world.ref().isSecret());
    const s32 partySize = m_party->partyCount(static_cast<s32>(m_party->size()));
    m_travel->bindTransporters(device, world, partySize);
    for (const DroppedItem& item : options.items) {
        world.placeItem(device, item.name, item.position);
    }
    world.setPlayerCount(partySize);
    m_hudLayer->beginRunes(device, world, partySize, party, *m_staticTextures);
    m_loot->beginChallenge();
    if (world.ref().isSecret() &&
        m_travel->challenge().state() == SecretChallenge::State::Inactive) {
        close();
        return false;
    }
    m_combat->prepareArena(device, world, services, partySize);
    m_party->observeLevels();
    world.startTriggers(m_triggers->visitors(), &m_party->towerAccess());
    m_audio->bindAmbience(world.layout(), &world.scene());
    loadFigures(device, world);
    m_output->offerSoundtracks();
    m_output->settleSoundtrack(true);
    m_audio->startMusic(services.assets,
                        world.level() != nullptr ? world.level()->musicVolume : 1.0f);

    m_dialogue->beginWelcome(options, party);
    const WorldLocator* arrival = world.arrivalPoint(options.arrivalWorld, &m_party->towerAccess());
    m_travel->beginSpawn(device,
                         options.position.has_value()
                             ? std::nullopt
                             : world.entranceCamera(arrival != nullptr ? arrival->next : 0),
                         m_cameras->bossCameraOn());
    m_combat->bindAttacks(device, world, services, *m_staticTextures, *m_output);
    m_arrivals->open(links.addons);
    m_level->markOpen();
    m_arrivals->noteStageOpened();
    m_travel->openCeremonies(world, m_hudLayer->hud().strings());
    log::info("Tower: {} in the party", m_party->size());
    log::info("Level {} ({}): {} exit portals", world.ref().name, world.ref().title,
              m_travel->portals().size());
    m_rendering->gatherLights();

    for (s32 seat = 0; seat < PlayLevelContext::kPlayerCount; ++seat) {
        m_combat->setCheats(seat, options.consoleCheats[static_cast<usize>(seat)]);
    }

    m_hudLayer->openStyle(links.hudStyles);
    return true;
}

void PlayScene::close() {
    m_arrivals->close();
    m_level->invalidateSnapshots();
    m_rendering->select(std::nullopt);
    m_originator->clear();
    m_output->disconnect();
    m_dialogue->bindGateways(nullptr);
    m_dialogue->clearCanvas();
    m_cameras->clearPresentation();
    m_travel->clearChallenge();
    m_combat->clearShake();
    m_hudLayer->clearChallenge();
    m_output->endRecordedAudio();
    m_audio->stopCues();
    m_dialogue->clearVisit();
    m_console->clearObjects();
    m_party->clearCheats();
    m_travel->clearRequest();
    m_console->resetSpawns();
    m_console->releaseArchives();
    m_travel->clearCeremonies();
    m_dialogue->clearMessages();
    m_level->clearPopulation();
    m_dialogue->clearFigure();
    m_travel->clearRoutes();
    m_travel->clearCutscene();
    m_combat->clearFixtures();
    m_travel->clearDeparture();
    m_rendering->clearFigures();
    m_hudLayer->clearCompass();
    m_travel->resetDeparture();
    m_combat->close();
    m_combat->clearClocks();
    m_party->restartTowerNotice();
    m_hudLayer->close();
    m_party->resetSeats();
    m_cameras->setSoloCameras(false);
    m_dialogue->setLiveHints(false);
    m_shop->close();
    m_staticTextures->releaseTextures();
    m_dialogue->clearWelcome();
    m_combat->clearLighting();
    m_party->clearGameOver();
    m_audio->close();
    m_travel->releaseFigures();
    m_party->clear();
    m_travel->clearArrival();
    m_combat->releaseWeapons();
    connectLevel(nullptr, nullptr);
    m_level->close();
}

void PlayScene::connectLevel(LevelWorld* world, RenderDevice* device) {
    m_level->connect(world, device);
    m_combat->connectLevel(world, device);
    m_party->connectLevel(world, device);
    m_hudLayer->connectLevel(world, device);
    m_console->connectLevel(world, device);
    m_originator->connectLevel(world, device);
    m_dialogue->connectLevel(world, device);
    m_cameras->connectLevel(world);
    m_triggers->connectLevel(world);
    m_travel->connectLevel(world);
    m_tick->connectLevel(world);
    m_rendering->connectLevel(world);
    m_encounter->connectLevel(world);
    m_imported->connectLevel(world);
    m_output->connectLevel(world);
}

void PlayScene::loadFigures(RenderDevice& device, LevelWorld& world) {
    const auto subjects = m_combat->loadFigures(device, world);
    m_cameras->frameParty(subjects, world);
}

void PlayScene::bindLevel(RenderDevice& device, LevelWorld& world, const GameServices& services,
                          std::span<const PartyMember> party) {
    m_party->openAccess(party);
    m_travel->bindPortals(device, world, services);
    m_combat->bindFixtures(device, world, services);
    m_travel->refusePortal(-1);
    m_travel->resetDeparture();

    m_travel->loadTransition(device);

    for (usize i = 0; i < world.layout().objects().size(); ++i) {
        if (world.layout().objects()[i].name == kTempleLight) {
            world.setObjectAlpha(i, 0.0f);
        }
    }
}

bool PlayScene::isOpen() const {
    return m_level->isOpen();
}

u64 PlayScene::loadGeneration() const {
    return m_level->generation();
}

bool PlayScene::beginRecordedAudio(u64 epoch) {
    return m_output->beginRecordedAudio(epoch);
}

bool PlayScene::continueRecordedAudio(u64 epoch) {
    return m_output->continueRecordedAudio(epoch);
}

void PlayScene::endRecordedAudio() {
    m_output->endRecordedAudio();
}

bool PlayScene::restartRecordedAudio(u64 epoch) {
    return m_output->restartRecordedAudio(epoch);
}

u64 PlayScene::recordedAudioEpoch() const {
    return m_output->recordedAudioEpoch();
}

const LevelSoundscape& PlayScene::audio() const {
    return *m_audio;
}

SceneSoundEvents::Result
PlayScene::reconcileRecordedAudio(u64 firstTick, std::span<const SceneSoundEvents::Frame> frames,
                                  std::optional<u64> newHead) {
    return m_output->reconcileRecordedAudio(firstTick, frames, newHead);
}

SceneSoundEvents::Result PlayScene::confirmRecordedAudio(u64 allSeatsThrough) {
    return m_output->confirmRecordedAudio(allSeatsThrough);
}

void PlayScene::dispatchRecordedAudio(const SceneSoundEvents::Result& result) {
    m_output->dispatchRecordedAudio(result);
}

void PlayScene::serviceRecordedAudio(f32 seconds) {
    m_output->serviceRecordedAudio(seconds);
}

bool PlayScene::dispatchOutput(const OutputLedger::Action& action) const {
    return m_output->dispatchOutput(action);
}

bool PlayScene::saveLocal(LocalSnapshot& saved) const {
    return m_originator->saveLocal(saved);
}

bool PlayScene::canRestoreLocal(const LocalSnapshot& saved) const {
    return m_originator->canRestoreLocal(saved);
}

bool PlayScene::restoreLocal(const LocalSnapshot& saved) {
    return m_originator->restoreLocal(saved);
}

bool PlayScene::matchesLocalControl(const LocalSnapshot& saved) const {
    return m_originator->matchesLocalControl(saved);
}

PlayInput PlayScene::captureNativeInput(s32 player, PlayInput input) const {
    return m_dialogue->captureNativeInput(player, std::move(input));
}

void PlayScene::pauseGameplaySounds() {
    m_output->pauseGameplaySounds();
}

void PlayScene::followSoundtrackSetting() {
    m_output->settleSoundtrack(false);
}

void PlayScene::holdSounds() {
    m_audio->holdSounds();
}

void PlayScene::releaseSounds() {
    m_audio->releaseSounds();
}

void PlayScene::holdMusic(bool held) {
    m_audio->holdMusic(held);
}

bool PlayScene::musicHeld() const {
    return m_audio->musicHeld();
}

void PlayScene::suspendForImportedLevel(bool preserveImportedSpeech) {
    m_imported->suspendForImportedLevel(preserveImportedSpeech);
}

void PlayScene::resumeAfterImportedLevel() {
    m_imported->resumeAfterImportedLevel();
}

bool PlayScene::recoverImportedDeparture() {
    return m_imported->recoverImportedDeparture();
}

void PlayScene::render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth,
                       f32 frameHeight, bool optionsOpen, f32 frameBlend) {
    m_rendering->render(device, frameProjection, frameWidth, frameHeight, optionsOpen, frameBlend);
}

std::span<const PlayerRuntime> PlayScene::participants() const {
    return m_party->members();
}

std::optional<NativeStateDigest::Digest>
PlayScene::nativeAgreementDigest(NativeDigestProfile* profile) {
    return m_originator->nativeAgreementDigest(profile);
}

std::optional<NativeStateDigest::Digest> PlayScene::nativeLocalDigest(const LocalSnapshot& saved) {
    return m_originator->nativeLocalDigest(saved);
}

bool PlayScene::nativePresentationReady() const {
    return m_originator->nativePresentationReady();
}

const LevelWorld* PlayScene::world() const {
    return m_level->world();
}

CameraView PlayScene::cameraView() {
    return PlayCameraFacade::cameraView();
}

u32 PlayScene::simulationTickRate() const {
    return m_level->simulationTickRate();
}

const PlayerActor* PlayScene::actor(s32 player) const {
    return m_party->actor(player);
}

const PlayerAnimator* PlayScene::animator(s32 player) const {
    return m_party->animator(player);
}

const TowerCamera& PlayScene::camera() const {
    return m_cameras->sharedCamera();
}

WorldCamera PlayScene::viewCamera() const {
    return m_cameras->viewCamera();
}

std::optional<Vec3> PlayScene::cursorAim(Vec2 cursor, const Vec3& position) const {
    return m_cameras->cursorAim(cursor, position);
}

const StartCamera& PlayScene::startCamera() const {
    return m_travel->arrival().camera();
}

SoundHandle PlayScene::music() const {
    return m_audio->music();
}

const LevelSoundscape& PlayScene::soundscape() const {
    return *m_audio;
}

SoundHandle PlayScene::voice() const {
    return m_audio->voice();
}

const ScrollBox& PlayScene::scroll() const {
    return m_dialogue->scroll();
}

s32 PlayScene::hintScrollOwner() const {
    return m_dialogue->hintOwner();
}

bool PlayScene::hintScrollShown() const {
    return m_dialogue->hintScrollShown();
}

std::optional<GatewayDestination> PlayScene::gatewayDeparture() const {
    return m_dialogue->gateway().departed();
}

bool PlayScene::cancelGatewayDeparture() {
    return m_travel->cancelGatewayDeparture();
}

const ExitPortals& PlayScene::portals() const {
    return m_travel->portals();
}

const LevelFixtures& PlayScene::fixtures() const {
    return m_combat->fixtures();
}

const LevelOpponents& PlayScene::opponents() const {
    return m_combat->opponents();
}

const Enemies& PlayScene::enemies() const {
    return m_combat->opponents().enemies();
}

const Generators& PlayScene::generators() const {
    return m_combat->opponents().generators();
}

const Critters& PlayScene::critters() const {
    return m_combat->opponents().critters();
}

const Bosses& PlayScene::bosses() const {
    return m_combat->bosses();
}

std::optional<BossView> PlayScene::bossView() const {
    return m_combat->bosses().present() ? std::optional<BossView>(m_combat->bosses().view())
                                        : std::nullopt;
}

const BossVictory& PlayScene::victory() const {
    return m_combat->bossSequence().victory().state();
}

std::optional<std::filesystem::path> PlayScene::memberFigureDirectory(usize partyIndex) const {
    return partyIndex < m_party->size() && m_party->member(partyIndex).figure != nullptr
               ? std::optional<std::filesystem::path>(
                     m_party->member(partyIndex).figure->directory())
               : std::nullopt;
}

bool PlayScene::hudVisible() const {
    return !m_party->gameOver().active() && !m_travel->cinematicBars();
}

void PlayScene::awardExperience(s32 player, s32 amount, bool kill) {
    m_party->awardExperience(player, amount, kill);
}

bool PlayScene::replaceSave(s32 player, CharacterSave save) {
    return m_party->replaceSave(player, std::move(save));
}
const CharacterSave* PlayScene::liveSave(s32 player) const {
    return m_party->liveSave(player);
}

void PlayScene::restat(s32 player) {
    m_party->restat(player);
}

bool PlayScene::relocate(const Vec3& position) {
    return m_cameras->relocate(position);
}

void PlayScene::setCheats(s32 player, const ConsoleCheats& cheats) {
    m_combat->setCheats(player, cheats);
}

const PlayScene::ConsoleCheats& PlayScene::cheats(s32 player) const {
    return m_party->cheats(player);
}

void PlayScene::setPartyCountOverride(std::optional<s32> count) {
    m_combat->setPartyCountOverride(count);
}

std::optional<s32> PlayScene::partyCountOverride() const {
    return m_party->partyCountOverride();
}

s32 PlayScene::partyCount(s32 present) const {
    return m_party->partyCount(present);
}

const std::optional<ConsoleTravelRequest>& PlayScene::consoleTravelRequest() const {
    return m_travel->consoleTravel();
}

void PlayScene::setHudHidden(bool hidden) {
    m_hudLayer->setHidden(hidden);
}

void PlayScene::setMenuOver(bool over) {
    m_hudLayer->setMenuOver(over);
}

void PlayScene::setLocalSeats(u8 mask) {
    m_party->setLocalSeats(mask);
}

void PlayScene::setSoloCameras(bool solo) {
    m_cameras->setSoloCameras(solo);
}

void PlayScene::setFixedRoster(bool fixed) {
    m_party->setFixedRoster(fixed);
}

void PlayScene::setLiveHints(bool live) {
    m_dialogue->setLiveHints(live);
}

void PlayScene::setTowerShop(ShopCatalog catalog) {
    m_shop->setCatalog(std::move(catalog));
}

const ShopCatalog* PlayScene::towerShop() const {
    return m_shop->catalog();
}

bool PlayScene::takesShopOrders(s32 seat) const {
    return m_shop->takesOrders(seat);
}

const ClassStats* PlayScene::classStats(s32 character) const {
    return m_shop->classStats(character);
}

void PlayScene::setViewSeat(s32 seat) {
    m_cameras->setViewSeat(seat);
}

void PlayScene::setViewOverride(const std::optional<WorldCamera>& camera) {
    m_cameras->setViewOverride(camera);
}

bool PlayScene::kill(s32 player) {
    return m_encounter->kill(player);
}

bool PlayScene::cull(s32 seat) {
    for (usize index = 0; index < m_party->size(); ++index) {
        const auto& player = m_party->member(index);
        if (player.actor.player() == seat) {
            if (!player.departed) {
                if (player.deathHeld >= 0) {
                    m_combat->attacksFor(*m_encounter)
                        .grabDeath(index, 0, false, player.actor.yaw());
                }
                m_party->cull(index);
                m_audio->forgetAnnouncements(seat);
                m_dialogue->releaseReader(seat);
                m_combat->forgetAttacks(index, seat);
            }
            return true;
        }
    }
    return false;
}

bool PlayScene::waitInTower(s32 player) {
    return m_motion->waitInTower(player);
}

bool PlayScene::noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw) {
    return m_console->noclipMove(player, offset, yaw);
}

std::optional<SceneSelection> PlayScene::pick(Vec2 cursor) {
    return m_rendering->pick(cursor);
}

void PlayScene::select(const std::optional<SceneSelection>& selection) {
    m_rendering->select(selection);
}

const std::optional<SceneSelection>& PlayScene::selection() const {
    return m_rendering->selection();
}

bool PlayScene::spawnObject(const LevelRef& level, std::string_view name, const Vec3& position,
                            f32 yaw) {
    return m_console->spawnObject(level, name, position, yaw);
}

const SpawnedObjects& PlayScene::spawnedObjects() const {
    return m_console->objects();
}

bool PlayScene::pressSwitch(usize index) {
    return m_console->pressSwitch(index);
}

bool PlayScene::unlockGate(usize index) {
    return m_console->unlockGate(index);
}

bool PlayScene::lockGate(usize index) {
    return m_console->lockGate(index);
}

bool PlayScene::setChestLocked(usize index, bool locked) {
    return m_console->setChestLocked(index, locked);
}

std::optional<s32> PlayScene::spawnGenerator(s32 kind, s32 tier, const Vec3& position, f32 yaw,
                                             const LevelRef& source) {
    return m_console->spawnGenerator(kind, tier, position, yaw, &source);
}
const ItemArchive* PlayScene::borrowItems(const LevelRef& level) {
    return m_console->borrowItems(level);
}

bool PlayScene::borrowOpponentSounds(const LevelInfo& source, const LevelAudioInfo* audio) {
    return m_console->borrowOpponentSounds(source, audio);
}

StatusBoxView PlayScene::status(s32 player) const {
    return PartyHud::status(player, m_party->members());
}

const PlayerRuntime* PlayScene::runtime(s32 player) const {
    return m_party->runtime(player);
}

void PlayScene::hurtPlayer(s32 player, f32 damage, HurtKind kind) {
    m_encounter->hurtPlayer(player, damage, kind);
}

void PlayScene::blast(const Vec3& position, f32 radius, f32 damage) {
    m_encounter->blast(position, radius, damage);
}

bool PlayScene::leaving() const {
    return m_travel->leaving();
}

bool PlayScene::canPause(s32 player) const {
    return m_travel->canPause(player);
}

bool PlayScene::canJoin(s32 player) const {
    return m_travel->canJoin(player);
}

PlayOptions PlayScene::reentry() const {
    return m_party->reentry();
}

const GameOver& PlayScene::gameOver() const {
    return m_party->gameOver();
}

const LevelRef& PlayScene::destination() const {
    return m_travel->destination();
}

bool PlayScene::secretTravel() const {
    return m_travel->secretTravel();
}

const SecretChallenge& PlayScene::challenge() const {
    return m_travel->challenge();
}

void PlayScene::suspendForChallenge() {
    m_passage->suspendForChallenge();
}

void PlayScene::resumeFromChallenge(std::span<const PartyMember> party) {
    m_loot->resumeFromChallenge(party);
}

void PlayScene::returnFromImportedChallenge(std::span<const PartyMember> party,
                                            const ImportedReturn& place) {
    m_travel->clearRequest();
    m_travel->returnParty(party, place);
}

std::vector<PartyMember> PlayScene::party() const {
    return m_party->party();
}

std::vector<PartyMember> PlayScene::abandonedParty(std::span<const PartyMember> party) const {
    return m_party->abandonedParty(party);
}

void PlayScene::startGameOver() {
    m_tick->startGameOver();
}

void PlayScene::setSaveSlot(s32 player, std::optional<usize> slot) {
    m_party->setSaveSlot(player, slot);
}

std::vector<LevelResults> PlayScene::levelResults() const {
    return m_party->levelResults();
}

void PlayScene::browseHud(s32 seat, const SelectorInput& presses) {
    m_hudLayer->browseHud(seat, presses);
}

const PickupHud& PlayScene::pickups() const {
    return m_hudLayer->hud().pickups();
}

bool PlayScene::spawning() const {
    return m_travel->arrival().active();
}

const PlayTravelFacade& PlayScene::travel() const {
    return *m_travel;
}
const PlayDialogueMediator& PlayScene::dialogue() const {
    return *m_dialogue;
}
const PlayPartyFacade& PlayScene::roster() const {
    return *m_party;
}
const PlayHudFacade& PlayScene::overlay() const {
    return *m_hudLayer;
}
const PlayCameraFacade& PlayScene::cameras() const {
    return *m_cameras;
}
const PlayCombatFacade& PlayScene::combat() const {
    return *m_combat;
}
}
