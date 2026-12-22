#pragma once

#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"
#include "engine/world/TreeModel.h"
#include "engine/world/WorldCamera.h"

#include "game/audio/AnnouncementSubject.h"
#include "game/audio/LegendSound.h"
#include "game/camera/BossCamera.h"
#include "game/camera/TowerCamera.h"
#include "game/characters/Vitality.h"
#include "game/combat/CombatArenaTarget.h"
#include "game/critters/CombatEvents.h"
#include "game/critters/CombatantAssets.h"
#include "game/level/ImportedActors.h"
#include "game/level/ImportedBoss.h"
#include "game/level/ImportedChallenge.h"
#include "game/level/ImportedGenerators.h"
#include "game/level/ImportedHazards.h"
#include "game/level/ImportedTargets.h"
#include "game/level/ImportedTransporter.h"
#include "game/level/ImportedWorldObject.h"
#include "game/level/ItemFigure.h"
#include "game/level/MissileStop.h"
#include "game/players/ItemPickup.h"
#include "game/widgets/DialoguePresentation.h"

namespace gdl {
class NativeStateDigest;
class StringTable;
}

namespace gdl::game {
class PlayerActor;
struct CharacterSave;
struct LegendProfile;
struct GeneratorEvent;
class DialoguePresentation;

/** Feedback for an already completed native pickup, never a second inventory grant.
 * Player identifies the input/HUD slot, not an index into the living visitors.
 * Native campaign awards leave offer empty rather than borrowing GDL relic kinds. */
struct ImportedPickup {
    s32 player = 0;
    ItemOffer offer;
    std::string name;
    ItemTaking taking;
    std::vector<std::string> scrollPages;
    bool scrollKeys = false; ///< explicit localization keys rather than authored document text
    std::optional<ImportedCoinCount> coinCount = std::nullopt;
    std::string helpText;
    ScrollStyle scrollStyle;
};

/** Presentation about each departing player's existing feet/orientation.
 * Optional native overrides leave ordinary Dark Legacy departures unchanged. */
struct ImportedDeparture {
    f32 yaw = 0;
    f32 scale = 1;
    const Texture* skin = nullptr; ///< owned by the imported level, preloaded before play
    bool finished = false;
    /** A native white-screen departure replaces the normal transition picture.
     * Null retains the usual post-departure black transition. */
    std::optional<f32> whiteFade;
    bool keepVisible = false; ///< stationary special exits retain the party until covered
    bool transportSound = true;
    std::optional<SceneFog> fog;
    TreeModel::SkinAlpha skinAlpha = TreeModel::SkinAlpha::PreserveCoverage;

    bool covered(bool transitionCovered) const {
        return finished &&
               (whiteFade ? std::isfinite(*whiteFade) && *whiteFade >= 1 : transitionCovered);
    }
};

/** Localized topic IDs supplied by a native resident, rendered by the shared menu. */
struct ImportedDialogue {
    struct Topic {
        s32 code = 0;
        std::string label;
    };
    /** Where the Sumner of a tower past the campaign's gateways offers them among his topics. */
    struct Gateways {
        usize row = 0; ///< the topic the gateway row stands before; the topics' count ends with it
        u8 world = 0; ///< the world whose tower this is, numbered as the scene's gateways number it
    };
    s32 player = 0;
    std::string title;
    std::vector<Topic> topics;
    std::optional<Gateways> gateways = std::nullopt; ///< none for a resident offering no gateways
};

/** The exit a seat stands on in an imported level, for the HUD. */
struct ImportedExit {
    std::optional<u32> code; ///< the exit's native destination code, where the level's HUD names it
    bool waiting = false;    ///< on it while not every living member is
};

/** Where an imported tower awards the promotions a party arrives owed, as the base game's tower
 * does at its own marks: where the wizard's apparition stands, the way it faces, and the view
 * that holds it and the party. */
struct ImportedPromotionStage {
    Vec3 apparition{0};
    f32 yaw = 0;
    WorldCamera view;
};

struct ImportedSoundFrame {
    virtual ~ImportedSoundFrame() = default;
    virtual void describe(NativeStateDigest& digest) const = 0;
    virtual bool matches(const ImportedSoundFrame& other) const = 0;
};

/** Native level presentation and scenery rules hosted by the ordinary gameplay scene.
 * Character controls, combat, inventory, HUD and pause remain PlayScene responsibilities.
 * Implementations retain their native archive resources for as long as LevelWorld uses them. */
class ImportedLevel {
public:
    struct Memento {
        virtual ~Memento() = default;
    };
    virtual ~ImportedLevel() = default;
    virtual void saveLocal(std::shared_ptr<Memento>& saved) const { saved.reset(); }
    virtual bool canRestoreLocal([[maybe_unused]] const Memento& saved) const { return false; }
    virtual bool restoreLocal([[maybe_unused]] const Memento& saved) { return false; }
    virtual bool appendImportedDigest([[maybe_unused]] NativeStateDigest& digest) const {
        return false;
    }
    /** Advance only a retained departure phrase while results/shop owns the
     * screen. Never resumes the old map's gameplay or ambient loops. */
    virtual void servicePreservedSpeech(f32 /*seconds*/) {}
    virtual void capturePresentation() = 0;
    /** Borrow the application's localized text for native scripted presentations. */
    virtual void bindStrings(const StringTable* /*strings*/) {}
    virtual const DialoguePresentation* messagePresentation() const { return nullptr; }
    /** Optional native entry title; resources and its clock belong to the adapter. */
    virtual void drawEntranceTitle(Canvas& /*canvas*/, f32 /*width*/) const {}
    /** The exit seat `seat` stands on; none off every exit. */
    virtual std::optional<ImportedExit> exitUnder(s32 /*seat*/) const { return std::nullopt; }
    /** The id of the HUD look native to this level's own game; empty for Dark Legacy's. */
    virtual std::string_view hudStyleId() const { return {}; }
    virtual std::vector<PointLight> pointLights() const { return {}; }
    virtual void update(f32 seconds, bool timeStopped) = 0;
    virtual void draw(RenderDevice& device, const Mat4& clip, const WorldCamera& camera,
                      TreeModel::Pass pass, f32 presentationAlpha) const = 0;
    /** Mark native moving surface owners once, then synchronize their tick poses
     * before the common player/enemy floor-riding phase. */
    virtual void bindCollision(WorldCollision& /*collision*/) const {}
    virtual void syncCollision(WorldCollision& /*collision*/) const {}
    /** Common HazardSurfaces flags, indexed by native collision owner. The
     * adapter resolves its own flag encoding and hierarchy before exposing them.
     * Empty retains the ordinary layout's hazard metadata. */
    virtual std::span<const u32> surfaceHazardFlags() const { return {}; }

    virtual std::optional<ImportedWorldObject> object(s32 /*id*/) const { return {}; }
    virtual std::optional<ImportedObjectHit> pickObject(const Vec3& /*origin*/,
                                                        const Vec3& /*direction*/,
                                                        const WorldCamera& /*view*/,
                                                        f32 /*alpha*/) const {
        return {};
    }
    virtual void highlightObject(RenderDevice& /*device*/, const Mat4& /*clip*/,
                                 const WorldCamera& /*view*/, f32 /*alpha*/, s32 /*id*/,
                                 const SelectionHighlight& /*highlight*/) const {}

    /** Where this level awards promotions to a party standing about `party`, its collision
     * `collision`; none for a level that is no tower, where they wait for one. */
    virtual std::optional<ImportedPromotionStage>
    promotionStage(const Vec3& /*party*/, const WorldCollision& /*collision*/) const {
        return std::nullopt;
    }
    virtual void resetCamera(std::span<const CameraSubject> /*subjects*/) {}
    /** Live boss floor anchor once the encounter has begun; null removes a defeated boss.
     * The native adapter owns its camera focus offset and fitting radius. */
    virtual void trackBoss(std::optional<Vec3> /*floorAnchor*/) {}
    /** Native arena cameras may also need live facing, size and activation state.
     * Floor-anchor-only adapters follow the boss once the encounter has begun. */
    virtual void trackBoss(const BossCameraSubject& subject) {
        if (subject.engaged) {
            trackBoss(std::optional<Vec3>{subject.position});
        }
    }
    virtual void followCamera(std::span<const CameraSubject> /*subjects*/, f32 /*seconds*/) {}
    virtual std::optional<WorldCamera> camera(f32 /*alpha*/ = -1.0f) const { return std::nullopt; }
    virtual std::optional<Vec3> cameraAttention() const { return std::nullopt; }
    /** A native camera can require a wider lens without changing saved video settings. */
    virtual f32 horizontalFov(f32 preferred) const { return preferred; }
    /** Imported worlds may keep the character's initial physical artwork size
     * without changing its stats, costume tier or growth powerups. */
    virtual bool playerLevelGrowth() const { return true; }
    /** The most health a character of experience level `level` holds here, which the scene
     * puts it back to after each update: the base game's limit unless the native game keeps
     * one of its own. */
    virtual s32 healthLimit(s32 /*level*/) const { return kHealthLimit; }
    /** Whether this is its game's tower, the place its stages are entered from: there is no
     * level to quit in it, and a party leaving the game from it gives nothing up. */
    virtual bool isTower() const { return false; }
    /** Whether a cutscene of the level's own is playing, from its cut to the hand-back of
     * play: the scene keeps its HUD off the screen for it. */
    virtual bool cutscenePlaying() const { return false; }
    /** Native opening cameras may hold both placed enemies and generator births.
     * Ordinary imported maps without a scripted opening are ready immediately. */
    virtual bool opponentsReady() const { return true; }
    /** Some native victory scripts protect the party without locking movement. */
    virtual bool protectsParty() const { return false; }
    virtual Vec3 resolveMovement(const Vec3& /*from*/, const Vec3& to, f32 /*radius*/,
                                 f32 /*height*/) const {
        return to;
    }
    /** The attempted step matters when a resident's solid volume stops it. */
    virtual void touchScenery(s32 /*player*/, const Vec3& /*from*/, const Vec3& /*to*/,
                              f32 /*radius*/, f32 /*height*/) {}
    /** Fresh interaction presses for this tick, indexed by input seat. Proximity
     * and modal admission remain the native resident's responsibility. */
    virtual void interactionButtons(u32 /*pressedSeats*/) {}
    virtual std::optional<ImportedDialogue> takeDialogue() { return {}; }
    virtual std::vector<std::string> answerDialogue(s32 /*topic*/) { return {}; }
    virtual void dismissDialogue() {}
    virtual bool takeShopRequest() { return false; }
    /** A native visit that opens on a script holding play, its party standing where it
     * arrived, sets that party up itself: it may turn the standing members it is handed and
     * returns true, and the scene then plays no materialisation effect or entrance sound
     * for them. The arrival hold and the characters' entrance still run. Asked once, as
     * the level opens; the actors stay the scene's. */
    virtual bool placeOpeningParty(std::span<PlayerActor*> /*party*/) { return false; }
    /** In place of updateParty on each update the scene holds the party still for its arrival
     * or a native script holding it (opponentsReady): the script may turn the standing members
     * it holds while they wait. Their places, and the rest of the actors, stay the scene's. */
    virtual void holdParty(std::span<PlayerActor* const> /*party*/) {}
    /** Post-motion living visitors only. Grants and local transport are native
     * level rules; the common scene still owns inventory and departure effects. */
    virtual void updateParty(std::span<PlayerActor*> /*players*/, f32 /*seconds*/,
                             bool /*timeStopped*/) {}

    /** Retained floor owners for ordinary enemies, including attached corpses.
     * Native pressure bridges may remain solid until these occupants leave. */
    virtual void supportOpponents(std::span<const s32> /*floorOwners*/) {}
    virtual std::vector<ImportedPickup> takePickups() { return {}; }
    virtual usize takeXrayReveals() { return 0; }
    virtual bool playXrayCue() { return false; }
    /** Ordinary melee, missiles and area effects share these native fixtures.
     * Inert bodies remain physical targets but never acquire an attack. */
    virtual std::vector<ImportedTarget> targets() const { return {}; }
    virtual bool strike(s32 /*target*/, f32 /*power*/, u32 /*flags*/, s32 /*byPlayer*/) {
        return false;
    }
    /** World collision can meet a breakable face before its attack proxy. */
    virtual bool strikeWorldObject(s32 /*object*/, f32 /*power*/, u32 /*flags*/, s32 /*byPlayer*/) {
        return false;
    }
    virtual std::vector<Obstacle> obstacles() const { return {}; }
    virtual std::span<const ImportedGenerator> importedGenerators() const { return {}; }
    virtual std::span<const ImportedActor> importedActors() const { return {}; }
    /** Admit contact-released native enemies into the ordinary pool. A refused
     * birth must remain pending rather than deleting its source fixture. */
    using EnemyRelease = std::function<bool(const EnemySpawn&)>;
    virtual void releaseEnemies(const EnemyRelease& /*release*/) {}
    /** Optional native body supplement, borrowed until this level unloads.
     * Movement/combat remain in the common pools, not in the asset adapter. */
    virtual ItemArchive* importedActorArchive(s32 /*kind*/) const { return nullptr; }
    virtual bool hasEnemyAssets() const { return false; }
    virtual std::unique_ptr<ItemArchive> loadEnemyAssets(s32 /*kind*/) const { return {}; }
    virtual const ImportedBoss* importedBoss() const { return nullptr; }
    /** Native support-trigger admission, before the boss's ordinary wake delay.
     * Existing importers and the base campaign remain immediately admitted. */
    virtual bool bossActivationReady(const Vec3& /*position*/) const { return true; }
    /** Campaign-local legendary weapons never consult or consume GDL relics. */
    virtual bool hasBossLegend(const CharacterSave& /*save*/) const { return false; }
    virtual bool consumeBossLegend(CharacterSave& /*save*/) { return false; }
    virtual ItemArchive* bossLegendArchive() const { return nullptr; }
    virtual const LegendProfile* bossLegendProfile() const { return nullptr; }
    /** Whether a legend item's rite here restrains the party as the base game's does: held
     * turned to the risen boss, no potion going off before its roar, and the item's bearer
     * taking hold of no partner until it is thrown. A native rite that holds its party its own
     * way answers no. */
    virtual bool legendRiteRestrainsParty() const { return true; }
    /** True handles this phase, including deliberate silence, without donor audio. */
    virtual bool playBossLegendSound(LegendSound /*phase*/) { return false; }
    /** A native importer either supplies its complete body/moves or throws.
     * Null retains the original donor path for importers without native assets. */
    virtual std::unique_ptr<CombatantAssets>
    loadBossAssets(RenderDevice& /*device*/, const std::filesystem::path& /*commonRoot*/) const {
        return {};
    }
    /** First actual boss wake/intro, after ordinary arrival/admission holds. */
    virtual void bossIntro(const Vec3& /*position*/) {}
    /** Authored boss SFXX arena impulse, distinct from its initial wake. */
    virtual void bossArenaCue(const Vec3& /*position*/) {}
    /** The boss's death has played and its hold begins, the boss standing on `position`: told
     * once, before bossDefeated. */
    virtual void bossDeathPlayed(const Vec3& /*position*/) {}
    /** Native death completion, after animation/hold; never a lethal-hit grant. */
    virtual void bossDefeated(const Vec3& /*position*/, std::span<PlayerActor*> /*players*/) {}
    virtual std::vector<Mat4> arenaAnchors() const { return {}; }
    virtual std::vector<CombatArenaTarget> arenaTargets() const { return {}; }
    virtual void activateArena(const CombatArenaActivation& /*activation*/) {}
    virtual bool arenaBlocksSegment(const Vec3& /*from*/, const Vec3& /*to*/,
                                    f32 /*radius*/) const {
        return false;
    }
    virtual std::vector<MissileStop> arenaMissileStops() const { return {}; }
    virtual void updateGenerators(std::span<const ImportedGeneratorState> /*states*/) {}
    virtual void watch(const ViewVolume& /*view*/) {}
    virtual std::vector<ImportedHazardHit> takeHazardHits() { return {}; }
    virtual void affectArea(const ImportedAreaDamage& /*damage*/) {}
    /** True means the native level owns this boss cue, including an explicitly
     * unsupported cue. Callers must not silently replace it with another game's audio. */
    virtual bool playOpponentSound(std::string_view /*name*/, const Vec3& /*position*/) {
        return false;
    }
    virtual bool playEnemyFeedback(const EnemyFeedback& /*feedback*/, f32 /*health*/) {
        return false;
    }
    virtual bool playEnemyCue(const EnemyCue& /*cue*/) { return false; }
    virtual bool playEnemyMelee(s32 /*kind*/, s32 /*tier*/) { return false; }
    virtual std::optional<bool> suicideUsesGas() const { return {}; }
    virtual bool playDeathCue(const DeathEvent& /*cue*/) { return false; }
    virtual bool setDeathContact(bool /*active*/) { return false; }
    virtual bool playGeneratorFeedback(const GeneratorEvent& /*event*/) { return false; }
    /** Called outside the native tick; shared audio settings and pause apply. */
    /** Optional complete narration replacement. An empty result preserves the
     * entire original announcement, including its character-name prefix. */
    virtual std::optional<SoundSequence>
    gameplayAnnouncement(std::span<const std::string_view> /*lines*/,
                         std::optional<AnnouncementSubject> /*subject*/) const {
        return {};
    }
    virtual void playSounds(SoundPlayer& /*player*/, const Vec3& /*listener*/) {}
    virtual std::shared_ptr<const ImportedSoundFrame>
    recordSounds([[maybe_unused]] const Vec3& listener) {
        return {};
    }
    virtual void dispatchSounds([[maybe_unused]] SoundPlayer& output,
                                [[maybe_unused]] const ImportedSoundFrame& frame) {}
    virtual void setSoundRecording([[maybe_unused]] bool record) {}
    struct MusicDuck {
        f32 seconds = 0;
        f32 scale = 1;
    };
    virtual std::optional<MusicDuck> ambientMusicDuck() const { return {}; }
    virtual void pauseSounds() {}
    virtual void stopSounds() {}
    virtual std::vector<ImportedTransporter> transporters() const { return {}; }
    virtual void playTransporterSound() {}
    virtual std::optional<ImportedChallenge> challenge() const { return std::nullopt; }
    virtual bool playChallengeCue(s32 /*second*/) { return false; }
    virtual bool endChallenge() { return false; }
    virtual std::vector<ImportedClassUnlock> takeClassUnlocks() { return {}; }
    virtual u16 heldClasses([[maybe_unused]] const CharacterSave& save) const { return 0; }
    virtual bool mayUnlockClasses() const { return false; }
    virtual bool travelRequested() const { return false; }
    /** Failed destination load: retain gameplay and require fresh exit admission. */
    virtual bool cancelDeparture() { return false; }
    virtual std::optional<ImportedDeparture> departure(f32 /*alpha*/ = -1.0f) const {
        return std::nullopt;
    }
};

} // namespace gdl::game
