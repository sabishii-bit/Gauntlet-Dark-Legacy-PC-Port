#pragma once
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"

#include "game/audio/LevelSoundscape.h"
#include "game/bosses/BossVictory.h"
#include "game/camera/TowerCamera.h"
#include "game/characters/ClassData.h"
#include "game/characters/LevelResults.h"
#include "game/context/GameServices.h"
#include "game/enemies/LevelOpponents.h"
#include "game/hud/PickupHud.h"
#include "game/hud/StatusBox.h"
#include "game/level/ExitPortals.h"
#include "game/level/LevelFixtures.h"
#include "game/level/LevelWorld.h"
#include "game/level/SecretChallenge.h"
#include "game/level/SpawnedObjects.h"
#include "game/party/PartyFigures.h" // IWYU pragma: export
#include "game/party/PartyMotion.h"
#include "game/party/PlayerAttacks.h" // IWYU pragma: export
#include "game/party/PlayerHealth.h"
#include "game/party/PlayerRuntime.h"
#include "game/party/PortalDeparture.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/InputCommand.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/SceneSelection.h"
#include "game/scenes/TowerCeremonies.h"
#include "game/scenes/play/PlayRecords.h"
#include "game/tower/GameOver.h"
#include "game/tower/LevelArrivalPresentation.h"
#include "game/tower/SumnerVisit.h"
#include "game/tower/TowerWelcome.h"

namespace gdl::game {
class TriggerCues;
class PlayLevelContext;
class PlayOutputFacade;
class PlayShopFacade;
class PlayRenderFacade;
class PlayEncounterMediator;
class PlayMotionMediator;
class PlayPickupMediator;
class ImportedPlayMediator;
class PlayTriggerMediator;
class PlayPortalMediator;
class PlayTickContext;
class PlayMementoOriginator;
class PlayArrivalMediator;
class PlayConsoleFacade;
class PlayTravelFacade;
class PlayDialogueMediator;
class PlayPartyFacade;
class PlayHudFacade;
class PlayCameraFacade;
class PlayCombatFacade;
class PlayScene {
public:
    PlayScene();
    ~PlayScene();
    GDL_NON_COPYABLE_NON_MOVABLE(PlayScene);
    static constexpr s32 kPlayerCount = static_cast<s32>(PlayOptions::kSeats);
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
              const Links& links = {});

    bool open(RenderDevice&, const GameServices&&, LevelWorld&, std::span<const PartyMember>,
              const PlayOptions& = {}, const Links& = {}) = delete;
    void close();
    const PlayTravelFacade& travel() const;
    const PlayDialogueMediator& dialogue() const;
    const PlayPartyFacade& roster() const;
    const PlayHudFacade& overlay() const;
    const PlayCameraFacade& cameras() const;
    const PlayCombatFacade& combat() const;
    bool isOpen() const;
    u64 loadGeneration() const;

    PlayOutcome update(f64 deltaSeconds, const Inputs& inputs);
    using RumbleOutput = play_records::RumbleCommand;
    using UnlockClassesOutput = play_records::UnlockClassesCommand;
    using ShopReceiptOutput = play_records::ShopReceipt;
    using OutputPayload = play_records::OutputPayload;
    using OutputLedger = play_records::OutputLedger;
    using ConsoleReply = play_records::ConsoleReply;
    using ConsolePlay = play_records::ConsolePlay;
    using RecordedStep = play_records::RecordedStep;
    using LocalStep = play_records::LocalStep;
    RecordedStep recordStep(u64 epoch, u64 tick, f64 deltaSeconds, const Inputs& inputs,
                            std::span<const ConsoleAction> actions = {});

    LocalStep step(f64 deltaSeconds, const Inputs& inputs, std::span<const ConsoleAction> actions);

    bool beginRecordedAudio(u64 epoch);
    bool continueRecordedAudio(u64 epoch);

    void endRecordedAudio();

    bool restartRecordedAudio(u64 epoch);
    u64 recordedAudioEpoch() const;
    const LevelSoundscape& audio() const;
    SceneSoundEvents::Result reconcileRecordedAudio(u64 firstTick,
                                                    std::span<const SceneSoundEvents::Frame> frames,
                                                    std::optional<u64> newHead = std::nullopt);
    SceneSoundEvents::Result confirmRecordedAudio(u64 allSeatsThrough);
    void dispatchRecordedAudio(const SceneSoundEvents::Result& result);
    void serviceRecordedAudio(f32 seconds);

    bool dispatchOutput(const OutputLedger::Action& action) const;

    using LocalSnapshot = PlayMemento;
    bool saveLocal(LocalSnapshot& saved) const;
    bool canRestoreLocal(const LocalSnapshot& saved) const;
    bool restoreLocal(const LocalSnapshot& saved);

    bool matchesLocalControl(const LocalSnapshot& saved) const;

    PlayInput captureNativeInput(s32 player, PlayInput input) const;

    void pauseGameplaySounds();

    void followSoundtrackSetting();

    void settlePresentation();

    void holdSounds();
    void releaseSounds();
    void holdMusic(bool held);
    bool musicHeld() const;

    void suspendForImportedLevel(bool preserveImportedSpeech = false);
    void resumeAfterImportedLevel();

    bool recoverImportedDeparture();
    void render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth, f32 frameHeight,
                bool optionsOpen = false, f32 frameBlend = -1.0f);

    std::span<const PlayerRuntime> participants() const;

    using NativeDigestProfile = PlayDigestProfile;
    std::optional<NativeStateDigest::Digest>
    nativeAgreementDigest(NativeDigestProfile* profile = nullptr);

    std::optional<NativeStateDigest::Digest> nativeLocalDigest(const LocalSnapshot& saved);

    bool nativePresentationReady() const;
    const LevelWorld* world() const;
    static CameraView cameraView();

    u32 simulationTickRate() const;
    const PlayerActor* actor(s32 player) const;

    const PlayerAnimator* animator(s32 player) const;
    const TowerCamera& camera() const;

    WorldCamera viewCamera() const;

    std::optional<Vec3> cursorAim(Vec2 cursor, const Vec3& position) const;

    const StartCamera& startCamera() const;

    SoundHandle music() const;
    const LevelSoundscape& soundscape() const;

    SoundHandle voice() const;

    const ScrollBox& scroll() const;

    s32 hintScrollOwner() const;

    bool hintScrollShown() const;

    std::optional<GatewayDestination> gatewayDeparture() const;

    bool cancelGatewayDeparture();

    const ExitPortals& portals() const;
    const LevelFixtures& fixtures() const;

    const LevelOpponents& opponents() const;
    const Enemies& enemies() const;
    const Generators& generators() const;
    const Critters& critters() const;

    const Bosses& bosses() const;

    std::optional<BossView> bossView() const;

    const BossVictory& victory() const;

    std::optional<std::filesystem::path> memberFigureDirectory(usize partyIndex) const;

    bool hudVisible() const;

    void awardExperience(s32 player, s32 amount, bool kill = true);

    const CharacterSave* liveSave(s32 player) const;
    bool replaceSave(s32 player, CharacterSave save);

    void restat(s32 player);

    bool relocate(const Vec3& position);

    void setCheats(s32 player, const ConsoleCheats& cheats);
    const ConsoleCheats& cheats(s32 player) const;

    void setPartyCountOverride(std::optional<s32> count);
    std::optional<s32> partyCountOverride() const;

    s32 partyCount(s32 present) const;
    const std::optional<ConsoleTravelRequest>& consoleTravelRequest() const;

    void setHudHidden(bool hidden);

    void setMenuOver(bool over);

    void setLocalSeats(u8 mask);

    void setSoloCameras(bool solo);

    void setFixedRoster(bool fixed);

    void setLiveHints(bool live);

    void setTowerShop(ShopCatalog catalog);
    const ShopCatalog* towerShop() const;
    bool takesShopOrders(s32 seat) const;
    const ClassStats* classStats(s32 character) const;

    void setViewSeat(s32 seat);

    void setViewOverride(const std::optional<WorldCamera>& camera);

    bool kill(s32 player);

    bool waitInTower(s32 player);
    bool cull(s32 seat);
    bool canRegroup(u32 hostSeats) const;
    bool preloadArrivals(std::span<const PartyMember> arrivals);
    bool admit(std::span<const PartyMember> arrivals, u32 hostSeats);

    bool noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw);

    bool pressSwitch(usize index);
    bool unlockGate(usize index);
    bool lockGate(usize index);
    bool setChestLocked(usize index, bool locked);

    std::optional<SceneSelection> pick(Vec2 cursor);

    void select(const std::optional<SceneSelection>& selection);
    const std::optional<SceneSelection>& selection() const;

    bool spawnObject(const LevelRef& level, std::string_view name, const Vec3& position, f32 yaw);
    const SpawnedObjects& spawnedObjects() const;

    std::optional<s32> spawnGenerator(s32 kind, s32 tier, const Vec3& position, f32 yaw,
                                      const LevelRef& source);
    const ItemArchive* borrowItems(const LevelRef& level);

    bool borrowOpponentSounds(const LevelInfo& source, const LevelAudioInfo* audio);

    StatusBoxView status(s32 player) const;

    const PlayerRuntime* runtime(s32 player) const;

    void hurtPlayer(s32 player, f32 damage, HurtKind kind);

    void blast(const Vec3& position, f32 radius, f32 damage);

    bool leaving() const;
    bool canPause(s32 player) const;

    bool canJoin(s32 player) const;

    PlayOptions reentry() const;
    const GameOver& gameOver() const;

    const LevelRef& destination() const;
    bool secretTravel() const;
    const SecretChallenge& challenge() const;

    void suspendForChallenge();

    void resumeFromChallenge(std::span<const PartyMember> party);
    void returnFromImportedChallenge(std::span<const PartyMember> party,
                                     const ImportedReturn& place);

    std::vector<PartyMember> party() const;

    std::vector<PartyMember> abandonedParty(std::span<const PartyMember> party) const;

    void startGameOver();

    void setSaveSlot(s32 player, std::optional<usize> slot);
    std::vector<LevelResults> levelResults() const;

    void browseHud(s32 seat, const SelectorInput& presses);

    const PickupHud& pickups() const;

    bool spawning() const;

    static std::filesystem::path costumeDirectory(const std::filesystem::path& unpackedRoot,
                                                  const CharacterSave& save);

private:
    RecordedStep advanceStep(u64 epoch, u64 tick, f64 deltaSeconds, const Inputs& inputs,
                             std::span<const ConsoleAction> actions, ConsolePlay play);

    void connectLevel(LevelWorld* world, RenderDevice* device);
    void loadFigures(RenderDevice& device, LevelWorld& world);
    void bindLevel(RenderDevice& device, LevelWorld& world, const GameServices& services,
                   std::span<const PartyMember> party);
    std::unique_ptr<TextureSet> m_staticTextures;
    std::unique_ptr<LevelSoundscape> m_audio;
    std::unique_ptr<TriggerCues> m_triggerCues;
    std::unique_ptr<PlayLevelContext> m_level;
    std::unique_ptr<PlayPartyFacade> m_party;
    std::unique_ptr<PlayCombatFacade> m_combat;
    std::unique_ptr<PlayDialogueMediator> m_dialogue;
    std::unique_ptr<PlayTravelFacade> m_travel;
    std::unique_ptr<PlayCameraFacade> m_cameras;
    std::unique_ptr<PlayOutputFacade> m_output;
    std::unique_ptr<PlayShopFacade> m_shop;
    std::unique_ptr<PlayHudFacade> m_hudLayer;
    std::unique_ptr<PlayConsoleFacade> m_console;
    std::unique_ptr<PlayRenderFacade> m_rendering;
    std::unique_ptr<PlayEncounterMediator> m_encounter;
    std::unique_ptr<PlayMotionMediator> m_motion;
    std::unique_ptr<PlayPickupMediator> m_loot;
    std::unique_ptr<ImportedPlayMediator> m_imported;
    std::unique_ptr<PlayTriggerMediator> m_triggers;
    std::unique_ptr<PlayPortalMediator> m_passage;
    std::unique_ptr<PlayTickContext> m_tick;
    std::unique_ptr<PlayMementoOriginator> m_originator;
    std::unique_ptr<PlayArrivalMediator> m_arrivals;
};
}
