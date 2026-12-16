#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#include "engine/assets/ItemArchive.h"
#include "engine/assets/TextureSet.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"
#include "engine/world/AmbientDimmer.h"
#include "engine/world/WorldCamera.h"

#include "game/audio/LevelSoundscape.h"
#include "game/audio/LevelSoundtracks.h"
#include "game/bosses/BossSequence.h"
#include "game/camera/BossCamera.h"
#include "game/camera/CameraShake.h"
#include "game/camera/StartCamera.h"
#include "game/camera/TowerCamera.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/ClassData.h"
#include "game/characters/LevelResults.h"
#include "game/characters/LevelWatch.h"
#include "game/characters/Party.h"
#include "game/config/ControlProfiles.h"
#include "game/context/GameServices.h"
#include "game/effects/EffectTrees.h"
#include "game/enemies/LevelOpponents.h"
#include "game/hud/ChallengeHud.h"
#include "game/hud/CompanionArrows.h"
#include "game/hud/CompassHud.h"
#include "game/hud/DarkLegacyHudPainter.h"
#include "game/hud/HudStyleSlot.h"
#include "game/hud/HudStyles.h"
#include "game/hud/HudView.h"
#include "game/hud/LevelMessages.h"
#include "game/hud/PartyHud.h"
#include "game/hud/RuneMeter.h"
#include "game/level/ExitPortals.h"
#include "game/level/FixtureHost.h"
#include "game/level/LevelFixtures.h"
#include "game/level/LevelTransporters.h"
#include "game/level/LevelWorld.h"
#include "game/level/NativeStateResources.h"
#include "game/level/SecretChallenge.h"
#include "game/level/SpawnedObjects.h"
#include "game/level/SwitchCutscene.h"
#include "game/level/TowerAccess.h"
#include "game/level/TriggerCues.h"
#include "game/mechanics/MechanicsFacade.h"
#include "game/party/AttackHost.h"
#include "game/party/PartyFigures.h"
#include "game/party/PartyMotion.h"
#include "game/party/PartyNames.h"
#include "game/party/PartyPickups.h"
#include "game/party/PickupPresentation.h"
#include "game/party/PlayerArsenal.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/PlayerFigure.h"
#include "game/party/PlayerHealth.h"
#include "game/party/PortalDeparture.h"
#include "game/players/PlayerActor.h"
#include "game/players/PlayerAnimator.h"
#include "game/players/TurboMeter.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/FrameEventLedger.h"
#include "game/rollback/InputCommand.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/ClassUnlocks.h"
#include "game/scenes/Haptics.h"
#include "game/scenes/ScenePicking.h"
#include "game/scenes/SceneSelection.h"
#include "game/scenes/SeatCameras.h"
#include "game/scenes/TowerCeremonies.h"
#include "game/scenes/TransitionScreen.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/tower/GameOver.h"
#include "game/tower/GatewayDeparture.h"
#include "game/tower/LevelArrivalPresentation.h"
#include "game/tower/LevelBeaten.h"
#include "game/tower/SumnerFigure.h"
#include "game/tower/SumnerVisit.h"
#include "game/tower/TowerGateways.h"
#include "game/tower/TowerWelcome.h"

namespace gdl::game {

class PlayScene {
public:
    static constexpr s32 kPlayerCount = PlaySessionState::kPlayerCount;
    static_assert(static_cast<usize>(kPlayerCount) == PlayOptions::kSeats);
    using ConsoleCheats = game::ConsoleCheats;
    using ConsoleTravelRequest = game::ConsoleTravelRequest;

private:
    using Simulation = PlayControlState;

public:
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
              const Links& links = {});

    bool open(RenderDevice&, const GameServices&&, LevelWorld&, std::span<const PartyMember>,
              const PlayOptions& = {}, const Links& = {}) = delete;
    void close();
    bool isOpen() const { return m_open; }
    u64 loadGeneration() const { return m_openGeneration; }

    PlayOutcome update(f64 deltaSeconds, const Inputs& inputs);
    struct RumbleOutput {
        s32 player = 0;
        s32 frames = 0;
        ControlFeedback feedback = ControlFeedback::Damage;
        bool operator==(const RumbleOutput&) const = default;
    };
    struct UnlockClassesOutput {
        u16 mask = 0;
        bool operator==(const UnlockClassesOutput&) const = default;
    };
    using OutputPayload = std::variant<RumbleOutput, UnlockClassesOutput>;
    using OutputLedger = FrameEventLedger<OutputPayload>;
    struct ConsoleReply {
        u8 seat = 0;
        std::string text;
    };

    enum class ConsolePlay : u8 { Offline, Shared };
    struct RecordedStep {
        PlayOutcome outcome = PlayOutcome::Running;
        OutputLedger::Journal journal;
        std::optional<SceneSoundEvents::Frame> audio;
        std::vector<ConsoleReply> consoleReplies;
    };

    RecordedStep recordStep(u64 epoch, u64 tick, f64 deltaSeconds, const Inputs& inputs,
                            std::span<const ConsoleAction> actions = {});

    struct LocalStep {
        PlayOutcome outcome = PlayOutcome::Running;
        std::vector<ConsoleReply> replies;
    };

    LocalStep step(f64 deltaSeconds, const Inputs& inputs, std::span<const ConsoleAction> actions);

    bool beginRecordedAudio(u64 epoch);

    void endRecordedAudio();

    bool restartRecordedAudio(u64 epoch);
    u64 recordedAudioEpoch() const { return m_recordedAudio.epoch(); }
    const LevelSoundscape& audio() const { return m_audio; }
    SceneSoundEvents::Result reconcileRecordedAudio(u64 firstTick,
                                                    std::span<const SceneSoundEvents::Frame> frames,
                                                    std::optional<u64> newHead = std::nullopt);
    SceneSoundEvents::Result confirmRecordedAudio(u64 allSeatsThrough);
    void dispatchRecordedAudio(const SceneSoundEvents::Result& result);
    void serviceRecordedAudio(f32 seconds);

    bool dispatchOutput(const OutputLedger::Action& action) const;

    class LocalSnapshot {
    public:
        LocalSnapshot();
        ~LocalSnapshot();
        LocalSnapshot(LocalSnapshot&&) noexcept;
        LocalSnapshot& operator=(LocalSnapshot&&) noexcept;
        LocalSnapshot(const LocalSnapshot&) = delete;
        LocalSnapshot& operator=(const LocalSnapshot&) = delete;

    private:
        friend class PlayScene;
        struct Data;
        std::unique_ptr<Data> m_data;
    };
    bool saveLocal(LocalSnapshot& saved) const;
    bool canRestoreLocal(const LocalSnapshot& saved) const;
    bool restoreLocal(const LocalSnapshot& saved);

    bool matchesLocalControl(const LocalSnapshot& saved) const;

    PlayInput captureNativeInput(s32 player, PlayInput input) const;

    void pauseGameplaySounds();

    void followSoundtrackSetting() { settleSoundtrack(false); }

    void settlePresentation();

    void holdSounds() { m_audio.holdSounds(); }
    void releaseSounds() { m_audio.releaseSounds(); }

    void suspendForImportedLevel(bool preserveImportedSpeech = false);
    void resumeAfterImportedLevel();

    bool recoverImportedDeparture();
    void render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth, f32 frameHeight,
                bool optionsOpen = false, f32 frameBlend = -1.0f);

    usize actorCount() const { return m_players.size(); }

    std::span<const PlayerRuntime> participants() const { return m_players; }

    struct NativeDigestProfile {
        struct Sample {
            std::string_view owner;
            f64 microseconds = 0;

            std::optional<NativeStateDigest::Digest> runningDigest;
        };
        std::vector<Sample> samples;
    };

    std::optional<NativeStateDigest::Digest>
    nativeAgreementDigest(NativeDigestProfile* profile = nullptr);

    std::optional<NativeStateDigest::Digest> nativeLocalDigest(const LocalSnapshot& saved);

    bool nativePresentationReady() const;
    const LevelWorld* world() const { return m_world; }
    static CameraView cameraView();

    bool cameraContinuous() const;
    u32 simulationTickRate() const {
        return m_services->config != nullptr ? m_services->config->timing.tickRate : 60;
    }

    const PlayerActor* actor(s32 player) const;

    const PlayerAnimator* animator(s32 player) const;
    const TowerCamera& camera() const { return m_camera; }

    WorldCamera viewCamera() const;

    WorldCamera simulationCamera() const;

    std::optional<Vec3> cursorAim(Vec2 cursor, const Vec3& position) const;

    const BossCamera& bossCamera() const { return m_sim.bossCamera; }
    bool bossCameraOn() const;
    BossCameraSubject bossSubject() const;
    const StartCamera& startCamera() const { return m_arrival.camera(); }

    SoundHandle music() const { return m_audio.music(); }
    const LevelSoundscape& soundscape() const { return m_audio; }

    SoundHandle voice() const { return m_audio.voice(); }

    SoundHandle fieldSound() const { return m_audio.fieldSound(); }
    bool exitFlameOn() const { return m_audio.exitFlameOn(); }
    Intro intro() const { return m_sim.welcome.intro(); }

    const std::optional<LevelBeaten>& levelBeaten() const { return m_levelBeaten; }
    const ScrollBox& scroll() const { return m_messages.scroll(); }
    std::optional<LevelMessages::Look> scrollLook() const { return m_messages.look(); }
    const HintMenu& hints() const { return m_sumnerVisit.menu(); }

    s32 hintScrollOwner() const { return m_sumnerVisit.active() ? m_sumnerVisit.owner() : -1; }

    bool hintScrollShown() const;

    const std::optional<GatewayDestination>& gatewayRequest() const {
        return m_gatewayDeparture.destination();
    }

    std::optional<GatewayDestination> gatewayDeparture() const {
        return m_gatewayDeparture.departed();
    }

    bool cancelGatewayDeparture();
    const PlayerMissiles& missiles() const { return m_arsenal.missiles(); }
    PlayerArsenal::SoundCapture captureWeaponSounds(PlayerArsenal::SoundObserver observer) {
        return {&m_arsenal, std::move(observer)};
    }
    bool projectilesAdvanced() const { return m_sim.projectilesAdvanced; }
    const ExitPortals& portals() const { return m_portals; }
    const LevelTransporters& transporters() const { return m_transporters; }
    const PortalDeparture& departure() const { return m_departure; }
    const SwitchCutscene& switchCutscene() const { return m_sim.switchCutscene; }
    const LevelFixtures& fixtures() const { return m_fixtures; }
    const Chests& chests() const { return m_fixtures.chests(); }
    const LockedGates& gates() const { return m_fixtures.gates(); }
    const Traps& traps() const { return m_fixtures.traps(); }
    const Breakables& barrels() const { return m_fixtures.barrels(); }
    const SafeRocks& safeRocks() const { return m_fixtures.safeRocks(); }
    const Rubble& rubble() const { return m_fixtures.rubble(); }
    const LevelOpponents& opponents() const { return m_opponents; }
    const Enemies& enemies() const { return m_opponents.enemies(); }
    Enemies& enemies() { return m_opponents.enemies(); }
    const Generators& generators() const { return m_opponents.generators(); }
    Generators& generators() { return m_opponents.generators(); }
    const PlacedEnemies& placedEnemies() const { return m_opponents.placements(); }
    const Critters& critters() const { return m_opponents.critters(); }
    const CritterStatues& statues() const { return m_opponents.statues(); }
    Critters& critters() { return m_opponents.critters(); }
    const EnemyMissiles& enemyMissiles() const { return m_opponents.missiles(); }
    const Bosses& bosses() const { return m_opponents.bosses(); }
    Bosses& bosses() { return m_opponents.bosses(); }

    std::optional<BossView> bossView() const {
        return m_opponents.bosses().present() ? std::optional<BossView>(m_opponents.bosses().view())
                                              : std::nullopt;
    }
    const BossMeters& bossMeter() const { return m_opponents.meter(); }

    const BossVictory& victory() const { return m_bossSequence.victory().state(); }

    std::optional<std::filesystem::path> memberFigureDirectory(usize partyIndex) const {
        return partyIndex < m_players.size() && m_players[partyIndex].figure != nullptr
                   ? std::optional<std::filesystem::path>(m_players[partyIndex].figure->directory())
                   : std::nullopt;
    }
    const HelpMessages& help() const { return m_hud.help(); }
    const PartyHud& hud() const { return m_hud; }
    bool cinematicBars() const;

    void markSelection(const SelectionHighlight* highlight);
    bool hudVisible() const { return !m_sim.gameOver.active() && !cinematicBars(); }
    const MoveStrikes& strikes() const { return m_attacks.strikes(); }
    const AmbientDimmer& dimmer() const { return m_sim.dimmer; }

    void awardExperience(s32 player, s32 amount, bool kill = true);

    CharacterSave* liveSave(s32 player);

    bool pressSwitch(usize index);

    bool unlockGate(usize index);
    bool lockGate(usize index);

    bool setChestLocked(usize index, bool locked);

    void restat(s32 player);

    bool relocate(const Vec3& position);

    void setCheats(s32 player, const ConsoleCheats& cheats);
    const ConsoleCheats& cheats(s32 player) const;

    void setPartyCountOverride(std::optional<s32> count);
    std::optional<s32> partyCountOverride() const { return m_sim.partyCountOverride; }

    s32 partyCount(s32 present) const;
    const std::optional<ConsoleTravelRequest>& consoleTravelRequest() const {
        return m_sim.consoleTravel;
    }

    void setHudHidden(bool hidden) { m_hudHidden = hidden; }
    bool hudHidden() const { return m_hudHidden; }

    void setMenuOver(bool over) { m_menuOver = over; }
    bool menuOver() const { return m_menuOver; }

    void setLocalSeats(u8 mask) { m_localSeats = mask; }

    void setSoloCameras(bool solo) { m_sim.soloCameras = solo; }
    bool soloCameras() const { return m_sim.soloCameras; }

    void setFixedRoster(bool fixed) { m_sim.fixedRoster = fixed; }
    bool fixedRoster() const { return m_sim.fixedRoster; }

    void setLiveHints(bool live) { m_sim.liveHints = live; }
    bool liveHints() const { return m_sim.liveHints; }

    bool soloViewActive() const;

    void setViewSeat(s32 seat) { m_seats.setViewSeat(seat); }
    s32 viewSeat() const { return m_seats.viewSeat(); }
    const TowerCamera& seatCamera(s32 seat) const;
    const CompanionArrows& companionArrows() const { return m_arrows; }

    void setViewOverride(const std::optional<WorldCamera>& camera);

    bool kill(s32 player);

    bool waitInTower(s32 player);

    bool noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw);

    std::optional<SceneSelection> pick(Vec2 cursor);

    void select(const std::optional<SceneSelection>& selection) { m_picking.select(selection); }
    const std::optional<SceneSelection>& selection() const { return m_picking.selection(); }

    bool spawnObject(const LevelRef& level, std::string_view name, const Vec3& position, f32 yaw);
    usize spawnedObjectCount() const { return m_spawned.count(); }
    const SpawnedObjects& spawnedObjects() const { return m_spawned; }

    ItemArchive* borrowItems(const LevelRef& level);

    bool borrowOpponentSounds(const LevelInfo& source, const LevelAudioInfo* audio);

    StatusBoxView status(s32 player) const { return PartyHud::status(player, m_players); }

    const TurboMeter* turboMeter(s32 player) const;

    const PlayerRuntime* runtime(s32 player) const {
        for (const PlayerRuntime& runtime : m_players) {
            if (runtime.actor.player() == player) {
                return &runtime;
            }
        }
        return nullptr;
    }

    bool fallen(s32 player) const;

    void hurtPlayer(s32 player, f32 damage, HurtKind kind);

    void blast(const Vec3& position, f32 radius, f32 damage);
    const TransitionScreen& transition() const { return m_transition; }

    bool leaving() const { return m_sim.leaving; }
    bool canPause(s32 player) const;

    bool canJoin(s32 player) const;

    PlayOptions reentry() const;
    const GameOver& gameOver() const { return m_sim.gameOver; }

    const LevelRef& destination() const { return m_sim.destination; }
    bool secretTravel() const { return m_sim.secretTravel; }
    const SecretChallenge& challenge() const { return m_sim.challenge; }
    std::optional<ChallengeHud::Look> hourglassLook() const;

    void suspendForChallenge();

    void resumeFromChallenge(std::span<const PartyMember> party);

    std::vector<PartyMember> party() const;

    std::vector<PartyMember> abandonedParty(std::span<const PartyMember> party) const;

    void startGameOver();

    void setSaveSlot(s32 player, std::optional<usize> slot);
    std::vector<LevelResults> levelResults() const;
    const EffectTrees& effects() const { return m_effects; }

    const PowerupSelector& selector(s32 player) const { return m_hud.selector(player); }

    void browseHud(s32 seat, const SelectorInput& presses);

    const SumnerHints& hintTexts() const { return m_sumnerVisit.texts(); }
    const PickupHud& pickups() const { return m_hud.pickups(); }
    const RuneMeter& runeMeter() const { return m_sim.runeMeter; }
    const AmbientSounds& ambience() const { return m_audio.ambience(); }

    bool spawning() const { return m_arrival.active(); }
    MissileStreak weaponStreak(const PlayerActor& actor) { return m_arsenal.weaponStreak(actor); }
    std::optional<f32> weaponTextureFrame(const PlayerFigure& figure) const {
        return m_arsenal.weaponTextureFrame(figure);
    }
    std::optional<PlayerArsenal::WeaponRider> weaponRider(const PlayerActor& actor,
                                                          PlayerFigure& figure) const {
        return m_arsenal.weaponRider(actor, figure);
    }
    const LevelArrivalPresentation& arrival() const { return m_arrival; }
    usize spawnEffectCount() const { return m_arrival.effectCount(); }

    std::optional<std::filesystem::path> seatFigureDirectory(s32 seat) const;

    bool weaponHeld(s32 player) const;

    static std::filesystem::path costumeDirectory(const std::filesystem::path& unpackedRoot,
                                                  const CharacterSave& save);
    const SumnerFigure& sumner() const { return m_sumner; }
    const TowerPromotion& promotion() const { return m_ceremonies.promotion(); }
    const TowerRelics& towerRelics() const { return m_ceremonies.relics(); }
    bool showingRelicCeremony() const { return relicCeremonyOn(); }
    s32 familiarTier(s32 player) const;

private:
    friend class ConsoleStage;
    u64 m_openGeneration = 0;
    Simulation m_sim;
    struct OutputFrame {
        u64 epoch = 0;
        u64 tick = 0;
        OutputLedger::Journal* journal = nullptr;
    };
    OutputFrame* m_outputFrame = nullptr;
    void emitOutput(OutputPayload payload);
    PlayOutcome advanceNative(f64 deltaSeconds, const Inputs& inputs);

    struct TickClock {
        s32 ticks = 0;
        f32 seconds = 0.0f;
    };

    TickClock beginTick(f64 deltaSeconds);
    PlayOutcome advanceGameOver(s32 ticks, f32 seconds);
    void advanceScroll(s32 ticks, const Inputs& inputs);
    PlayOutcome advanceDeparture(s32 ticks, f32 seconds, const Inputs& inputs);
    void advanceHintScroll(s32 ticks, f32 seconds, const Inputs& inputs);
    void advanceEntrance(s32 ticks, f32 seconds, const Inputs& inputs);
    PlayOutcome advancePlay(s32 ticks, f32 seconds, const Inputs& inputs);

    void advancePowerupsAndWorld(s32 ticks, f32 seconds, bool held);
    std::vector<CameraSubject> advancePartyMotion(s32 ticks, f32 seconds, const Inputs& inputs,
                                                  bool held);
    void advanceCombat(s32 ticks, f32 seconds, bool held);
    void advanceImportedLevel(f32 seconds, std::vector<CameraSubject>& subjects,
                              const Inputs& inputs);

    void holdImportedParty();
    void applyImportedHazards(ImportedLevel& imported);
    void presentImportedPickups(ImportedLevel& imported);
    void advanceTriggers(f32 seconds);
    std::optional<PlayOutcome> advancePortals(s32 ticks, f32 seconds, const Inputs& inputs);
    void advanceCameras(f32 seconds, const std::vector<CameraSubject>& subjects);
    void advanceRuneMeter();

    std::string applyConsoleAction(const ConsoleAction& action, ConsolePlay play);

    RecordedStep advanceStep(u64 epoch, u64 tick, f64 deltaSeconds, const Inputs& inputs,
                             std::span<const ConsoleAction> actions, ConsolePlay play);
    void advanceConsoleFlight(f64 deltaSeconds, const Inputs& inputs);
    bool registerNativeDigestResources();
    bool appendSceneDigest(NativeStateDigest& digest, const LocalSnapshot* saved,
                           NativeDigestProfile* profile = nullptr) const;

    static const auto& sceneOwners();
    NativeStateResources m_nativeDigestResources;

    PartyFigures::Scene figureScene(f32 frameBlend = 1.0f);
    void drawShadows(RenderDevice& device, const Mat4& clip, const Vec3& eye, f32 frameBlend,
                     f32 opponentBlend);
    bool scriptedCamera() const;

    WorldCamera presentedCamera() const;
    const std::optional<WorldCamera>& previousViewCamera() const;
    WorldCamera cameraOfSeat(s32 seat) const;

    WorldCamera cameraFor(const PlayerActor& actor) const;

    std::vector<f32> movementYaws(f32 shared) const;

    u8 arrowOwnSeats() const;
    using SeatCameraStates = SeatCameras::States;
    static_assert(SeatCameras::kSeats == static_cast<usize>(kPlayerCount));
    SeatCameraStates seatCameraStates() const;

    std::vector<CameraSubject> partySubjects(const Vec3& displacement) const;

    void resetSeatCameras(std::span<const CameraSubject> subjects,
                          std::span<const WorldLocator> markers, const CameraRange& range);
    void followSeatCameras(std::span<const CameraSubject> subjects, f32 seconds);
    void snapSeatCameras(std::span<const CameraSubject> subjects);
    void watchOpponents(bool standPlaced = true);
    void gatherLights();
    void beginChallenge();
    void collectChallengeCoin(usize item);
    bool updateChallenge(f32 seconds);
    void spawnParty(std::span<const PartyMember> party, const PlayOptions& options);
    void throwWeapon(const PlayerActor& actor);
    u32 acceptedPlayers(const Inputs& inputs) const;
    std::vector<TriggerVisitor> visitors() const;

    std::vector<PortalVisitor> portalVisitors(const Inputs* inputs = nullptr) const;

    std::vector<s32> occupiedFloors() const;
    PartyPickups::Services pickupServices();

    class PickupRouting final : public PickupPresentation {
    public:
        explicit PickupRouting(PlayScene& scene) : m_scene(scene) {}
        void addCard(s32 seat, std::string_view texture) override;
        void showCount(s32 seat, std::string_view icon, s32 count, s32 total) override;
        void focusPickup(const PlayerActor& actor, s32 kind, u32 flags) override;
        void showRelics() override;

    private:
        PlayScene& m_scene;
    };
    void praiseStreaks(f32 seconds);

    void syncMechanics();

    void drawMechanicsHud();

    HudView hudView(const Mat4& clip, const Mat4& canvasProjection, f32 width, f32 height,
                    bool otherLook) const;

    std::string_view configuredHudStyle() const;

    void offerSoundtracks();

    void settleSoundtrack(bool force);

    std::vector<HudMember> hudMembers() const;

    bool hudBrowsable(s32 seat) const;

    s32 liveHintReader() const;
    bool leaveBy(usize portal);
    void updateFixtures(s32 ticks, f32 seconds);
    void updateTransporters(s32 ticks, f32 seconds, bool held);
    void updateSwitchCutscene(s32 ticks, f32 seconds);

    class FixtureRouting final : public FixtureHost {
    public:
        explicit FixtureRouting(PlayScene& scene) : m_scene(scene) {}
        void hurtMember(usize member, f32 damage, HurtKind kind, bool directed,
                        const PlayerImpact& impact) override;
        bool lesson(s32 id, usize member) override;
        void card(s32 seat, std::string_view name) override;
        void blastOpponents(const Vec3& position, f32 radius, f32 damage, std::vector<s32>& reached,
                            u32 flags) override;
        bool releaseEnemy(s32 record, const Vec3& position, s32 count) override;
        void shatterPotion(s32 kind, const Vec3& position) override;

    private:
        PlayScene& m_scene;
    };

    class AttackRouting final : public AttackHost {
    public:
        explicit AttackRouting(PlayScene& scene) : m_scene(scene) {}
        void hurtByAttack(usize member, f32 damage, HurtKind kind,
                          const PlayerImpact& impact) override;
        void meleeHit(s32 seat) override;

    private:
        PlayScene& m_scene;
    };

    class OpponentRouting;

    class BossRouting;

    void advanceOpponents(s32 ticks, f32 seconds);

    void settleOpponentRewards();
    PlayerAttacks::Targets attackTargets();
    void answerTowerPrompts(const Inputs& inputs);
    void hurt(usize index, f32 damage, HurtKind kind, HurtSource source,
              const PlayerImpact& impact = {}, bool armorAbsorbed = false);

    PlayerHealth::Events healthEvents(usize index, PlayerRuntime& runtime);
    void updateEnemies(s32 ticks, f32 seconds);
    void strikeEnemy(s32 id, f32 power, u32 flags, const Vec3& direction, s32 byPlayer);
    void strikeGenerator(s32 id, f32 power, s32 byPlayer);
    void strikeCritter(s32 id, f32 power, u32 flags, const Vec3& direction, s32 byPlayer,
                       std::optional<Vec3> where = std::nullopt, bool close = false);
    void updateVictory(s32 ticks, f32 seconds);
    void settleBlasts();
    bool postHelp(s32 id, usize index, s32 number = -1);

    void updateLevels();

    void holdHealthToLimit();
    void updatePromotion(s32 ticks, f32 seconds);
    void updateTowerRelics(s32 ticks, f32 seconds);

    bool ceremoniesWaiting() const;

    bool importedScriptHolds() const;
    bool relicCeremonyOn() const;

    bool relicsLead() const;
    static constexpr s32 kLevelUpHealth = 100;
    void sayWithName(usize index, std::string_view line, f32 wait);
    void updateHazardSurfaces(f32 seconds);
    void launchWeapon(usize index, const Vec3& direction, f32 scale, bool spreads);

    std::optional<Vec3> assistedAim(usize index, const Vec3& direction);
    usize standingCount() const;
    bool isDown(usize index) const {
        return index < m_players.size() && m_players[index].life != PlayerLife::Standing;
    }
    void updateAmbience();
    void gatherRecordedAudio(const Inputs& inputs, PlayOutcome outcome);
    void beginSpawn(RenderDevice& device, const std::optional<WorldCamera>& marker);
    bool anyButton(const Inputs& inputs) const;
    bool openMessage(std::string_view name, usize page);

    void arrivalScrollOpened(TowerWelcome::Due opened);
    void handleTriggerEvents();

    class MotionRouting;

    std::vector<CameraSubject> stepParty(std::span<const PlayInput> inputs, bool held,
                                         std::span<const f32> yaws, s32 ticks, f32 seconds);
    ScenePicking::Scene pickingScene();
    TowerCeremonies::Scene ceremonyScene();
    void perform(usize index, PartyMotion::Action action);
    Vec3 limitStep(usize index, const Vec3& before, const Vec3& after) const;
    void updateSumnerVisit(f32 seconds);
    void updateHints(const Inputs& inputs, s32 ticks);
    void openImportedDialogue();
    bool importedOpening() const;
    void updateImportedDialogue(const Inputs& inputs, s32 ticks);

    bool offersGateways() const;

    void openGatewayChoices();

    bool takeGatewayChoice(s32 code);

    bool advanceGatewayDeparture(s32 ticks);

    RenderDevice* m_device = nullptr;
    const GameServices* m_services = &GameServices::none();
    Links m_links;
    std::optional<LevelBeaten> m_levelBeaten;
    LevelWorld* m_world = nullptr;
    CompassHud m_compass;
    ClassDataSet m_classes;
    PartyHud m_hud;
    DarkLegacyHudPainter m_darkLegacyHud;
    HudStyleSlot m_hudStyle;

    std::string m_soundtrack{kDarkLegacySoundtrack};
    PickupRouting m_pickupRouting{*this};
    Canvas m_canvas;
    TowerCamera m_camera;
    SeatCameras m_seats;
    std::optional<Mat4> m_presentedClip;
    WorldCamera m_presentedView;
    f32 m_presentedWorldAlpha = -1;
    std::optional<Mat4> m_presentedCanvas;
    std::optional<WorldCamera> m_previousCamera;
    std::optional<WorldCamera> m_previousSeatView;
    std::optional<WorldCamera> m_viewOverride;
    ScenePicking m_picking;
    std::vector<PlayerRuntime> m_players;
    LevelSoundscape m_audio;
    SceneSoundEvents m_recordedAudio;
    ChallengeHud m_challengeHud;
    MechanicsFacade m_mechanics;
    bool m_previousBossCamera = false;
    bool m_hudHidden = false;
    bool m_menuOver = false;
    u8 m_localSeats = 0xF;
    bool m_open = false;
    const Texture* m_glowSheet = nullptr;
    SumnerFigure m_sumner;
    TextureSet m_staticTextures;
    LevelMessages m_messages;
    PlayerArsenal m_arsenal;
    ExitPortals m_portals;
    LevelTransporters m_transporters;
    PlayerAttacks m_attacks;
    AttackRouting m_attackRouting{*this};
    LevelFixtures m_fixtures;
    FixtureRouting m_fixtureRouting{*this};
    LevelOpponents m_opponents;
    SpawnedObjects m_spawned;
    std::vector<std::pair<std::string, std::unique_ptr<LevelItemArchives>>> m_borrowedItems;
    TransitionScreen m_transition;
    EffectTrees m_effects;
    std::vector<PointLight> m_lights;
    BossSequence m_bossSequence;
    SumnerVisit m_sumnerVisit;

    GatewayDestination m_gatewayHere;
    std::vector<GatewayChoice> m_gatewayChoices;
    GatewayDeparture m_gatewayDeparture;
    TowerCeremonies m_ceremonies;
    TriggerCues m_triggerCues;

    ItemArchive m_weapons;
    LevelArrivalPresentation m_arrival;
    PortalDeparture m_departure;
    PartyFigures m_figures;
    PartyNames m_names;
    CompanionArrows m_arrows;
};

}
