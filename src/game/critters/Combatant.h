#pragma once
#include <array>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/AnimationPlayer.h"
#include "engine/world/TreePose.h"
#include "engine/world/WorldCollision.h"
#include "engine/world/WorldLighting.h"

#include "game/combat/CombatArenaTarget.h"
#include "game/combat/DamageTypes.h"
#include "game/critters/CombatEvents.h"
#include "game/critters/CombatantAssets.h"
#include "game/critters/CombatantGaze.h"
#include "game/critters/CombatantProjectile.h"
#include "game/critters/CombatantVisual.h"
#include "game/critters/CritterArea.h"
#include "game/critters/CritterPatrol.h"
#include "game/critters/CritterPressure.h"
#include "game/critters/MoveNodeTrail.h"
#include "game/enemies/Enemies.h"
#include "game/level/CombatantObstacle.h"
#include "game/level/HazardSurfaces.h"

namespace gdl::game {
/** A great one's blow on something it walked into, for the level to deal. */
struct CombatantRam {
    s32 id = -1;
    f32 damage = 0.0f;
    bool operator==(const CombatantRam&) const = default;
    friend void visitNativeState(NativeStateDigest& digest, const CombatantRam& state) {
        digest.fields<2>(state);
    }
};

/** One fighter. Executes authored moves with family policy, without owning a population.
 * Assets are borrowed and must outlive this actor and any emitted projectiles/effects. */
class Combatant {
public:
    Combatant() = default;
    Combatant(const Combatant&) = delete;
    Combatant& operator=(const Combatant&) = delete;
    Combatant(Combatant&&) = delete;
    Combatant& operator=(Combatant&&) = delete;
    ~Combatant() = default;
    static constexpr f32 kBlockShare = 0.25f;
    static constexpr f32 kKillShare = 0.2f;
    static constexpr f32 kRoarAfter = 50.0f;
    static constexpr std::array<f32, 5> kRoarShares{1.0f, 1.0f, 1.5f, 2.0f, 2.0f};
    static constexpr f32 kRoarMemory = 3.0f;
    static constexpr s32 kFlashTicks = 4; ///< two 30 Hz frames
    static constexpr u32 kFlashesWhole =
        damage::kSuperShot | damage::kMagic | damage::kKnockOver | damage::kKnockDown;
    static constexpr f32 kUnderLevelLoss = 0.02f;
    /** A boss's share of harm by how many are in the game (lbl_8011AEC0). */
    static constexpr std::array<f32, 5> kBossShares{1.0f, 1.0f, 0.5f, 0.3f, 0.2f};
    static constexpr s32 kTicksPerSecond = 60;
    /** Replaces the actor state; pending events survive until taken or explicitly cleared. */
    bool spawn(CombatantAssets& stock, s32 id, const Vec3& position, f32 yaw,
               const WorldCollision* collision, const EnemyScales& scales, char realm);
    /** Independently controlled branches share assets and the body's placement. */
    const Combatant* child(s32 id) const;
    usize childCount() const { return m_sim.childCount; }
    void clear();
    /** Static stage attachment points supplied by the encounter, not player targets. */
    void setArenaAnchors(std::span<const Mat4> anchors);
    void setArenaTargets(std::span<const CombatArenaTarget> targets);
    bool raisesArenaRocks() const;
    /** Captures encounter pressure's one-time level bonus before the wake delay;
     * subsequent calls refresh participation without recalculating that bonus. */
    void captureEncounterPlayers(std::span<const EnemyView> players);
    void update(s32 ticks, f32 seconds, std::span<const EnemyView> players,
                std::span<const Combatant> peers = {}, bool timeStopped = false);
    /** A great one follows the moving floor it last stood on, without advancing combat or
     * animation; a boss settles in its own update instead (settleOnFloor). */
    void syncFloor();
    /** A boss body's floor probe after its step (CritterBossAI's FloorCollide, 0x8003a2d4):
     * stands it and its parts on the highest boss-side floor within reach under it and returns
     * that floor. What was captured to draw from is left as it was, so the draw blends the
     * floor's motion. None for the great ones, a part, or without collision. */
    std::optional<FloorHit> settleOnFloor();
    /** The floor a boss's probe finds under `from`: the highest boss-side floor from four above
     * it to a thousand below (FloorCollide's window, from the placement in CritterInitGeo
     * 0x8003e60c and after each step in CritterBossAI 0x8003a2d4). */
    static std::optional<FloorHit> bossFloorUnder(const WorldCollision& collision,
                                                  const Vec3& from);
    /** Takes a boss body standing still back into its territory, its parts with it, as
     * CritterTranslate does on the zero pace of its INIT while the boss sleeps (0x8003a218).
     * Nothing for the great ones, a part, a dying body or one without a territory. */
    void holdTerritory();
    /** Healing credit after armor/party scaling, before level and hit-node adjustments. */
    f32 hurt(const EnemyHit& hit, s32 partId = -1);
    /** Records a routed hit's nominal damage to a player, after contact/cooldown gates. */
    void damagedPlayer(s32 player, f32 amount, s32 partId = -1);
    /** The key a player's blows wait under is its seat and one; the fighter's own effects take
     * this one, past every seat, as the original's effect ids start there (sfx.c 4039, 4159). */
    static constexpr s32 kOwnEffectKey = 256;
    /** Holds the part `partId` (this fighter, or one of its heads by its id) from `key`'s blows
     * for `seconds`, as fn_80037ED0 does: in the first of its four waits that has run out, else
     * in place of the one with the least time left, the first of those that tie; never for no
     * time at all. */
    void holdHits(s32 key, f32 seconds, s32 partId = -1);
    void forgetHits(s32 key) {
        for (auto& wait : m_sim.actor.hitWaits) {
            if (wait.key == key) {
                wait = {};
            }
        }
        for (auto& head : children()) {
            head->forgetHits(key);
        }
    }
    /** Whether `key`'s blows still wait on the part `partId`, as CritterNoHit asks: on the part
     * itself, then on its body for a head, or on any of its heads for a body. */
    bool hitWaiting(s32 key, s32 partId = -1) const;
    /** Runs `seconds` of game time off its waits and its heads', whatever it is doing: the
     * original's are times on the clock (CritterNoHit), which run out asleep too. */
    void runDownHitWaits(f32 seconds);
    /** An effect of its own started (CritterDoTexmodNode, 0x8003D288): it holds a wait under
     * kOwnEffectKey for 999 seconds, unless it is a boss's. */
    void holdOwnEffect();
    /** The level's harmful surfaces, which hurt it where it walks against or onto them
     * (CritterWorldDamage); borrowed, none for nothing. */
    void setHazards(const HazardSurfaces* hazards) { m_sim.hazards = hazards; }
    /** What of the level's stands where it walks this update. */
    void setObstacles(std::span<const CombatantObstacle> items) { m_obstacles = items; }
    /** The swarm its blows and effects, and its heads', meet this update; borrowed for it. */
    void setSwarm(std::span<const EnemyBody> bodies) { m_swarm = bodies; }
    /** Its harm to the swarm since it was last taken: its treads, blows and effects' hits. */
    std::vector<CombatTrample> takeTramples() { return std::exchange(m_sim.tramples, {}); }
    std::vector<CombatantRam> takeRams() { return std::exchange(m_sim.rams, {}); }
    std::vector<CombatPush> takePushes() { return std::exchange(m_sim.pushes, {}); }
    /** Sets it walking the level's lookouts from the chained one nearest it, within ten
     * (CritterNewInst's round for a general); with `sight` over nought it takes only a player
     * whose target score is within it meanwhile (the placement's radius at the level's sight
     * scale, CritterGetSingleTargetPlayer). `route` is borrowed for the round. */
    void startPatrol(const LookoutRoute* route, f32 sight = 0.0f);
    bool patrolling() const { return m_sim.actor.patrol.active(); }
    /** The lookout it makes for, by its place in the route; -1 for none. */
    s32 lookout() const { return m_sim.actor.patrol.lookout(); }
    void freeze(s32 ticks);
    void blind(s32 ticks);
    /** MBSetObject-style replacement of one mesh from this actor's own archive.
     * Keeps the animated node/children; an empty object restores the original. */
    bool replaceNodeModel(RenderDevice& device, std::string_view node, std::string_view object);
    void curb(f32 seconds);
    void resize(f32 scale);
    /** The scale the party's enemy shrinkers hold it at (`EnemyShrink`): a great one, never a
     * boss, is then drawn and shadowed at it over its own size, takes double and deals half,
     * yet is met and strikes where its whole body stands. */
    void setShrink(f32 scale);
    f32 shrink() const { return m_sim.actor.shrink; }
    void tint(Color color) { m_sim.actor.tint = color; }
    void hold(bool held);
    /** While a legend item's rite runs, a boss takes its harm whole, however many play. */
    void takeFullHarm(bool full) { m_sim.fullHarm = full; }
    /** The party size its share of harm, worth and roars go by in place of the players
     * standing (the console's party count); none counts those standing. */
    void setPartyCount(std::optional<s32> players) { m_partyCount = players; }
    void roar();
    bool present() const { return m_sim.actor.state != State::Inactive; }
    /** Never reused by this pool slot, including across clear(). */
    u64 incarnation() const { return m_sim.incarnation; }
    std::vector<CombatantVisual> visuals(const CameraFrame* camera = nullptr,
                                         bool healthBars = true) const;
    bool alive() const { return m_sim.actor.state == State::Active; }
    bool dying() const { return m_sim.actor.state == State::Dying; }
    /** Whether its death has played: dying, the animation of a held DEATH done and its hold
     * running out (CritterBossAI sets gBossDead then, 0x8003a0f8-0x8003a108). */
    bool deathPlayed() const;
    s32 id() const { return m_sim.id; }
    CombatantKind kind() const {
        return data() != nullptr ? data()->kind() : CombatantKind::Unknown;
    }
    f32 health() const { return m_sim.actor.health; }
    bool flashing() const { return m_sim.actor.flashTicks > 0; }
    static f32 roarThreshold(s32 players);
    f32 maxHealth() const { return m_sim.actor.maxHealth; }
    const Vec3& position() const { return m_sim.actor.position; }
    /** The original's c.pos (targetingOrigin): what its targeting measures from, and what a
     * player's step that meets it is put out from. Only while it is present. */
    Vec3 origin() const { return targetingOrigin(m_sim.actor); }
    /** Retained native support, including the dying pose. */
    s32 floorObject() const {
        return present() && m_sim.actor.floor ? m_sim.actor.floor->object : -1;
    }
    f32 yaw() const { return m_sim.actor.yaw; }
    f32 radius() const { return data() != nullptr ? data()->radius() : 0; }
    s32 target() const { return m_sim.actor.target; }
    bool moveDone() const { return m_sim.actor.moveDone; }
    /** The animation of the move it plays: its sequence, frame and clock. */
    const AnimationPlayer& animation() const { return m_sim.actor.player; }
    /** Which of the move's sounds it has given: bit 0 the move's own, bit 1 its second, then
     * each strike's; bits 6 and 7 whether each slot's blow that strikes once a move is spent. */
    u32 soundsGiven() const { return m_sim.actor.soundsGiven; }
    /** The attack pattern it works through, -1 for none. */
    s32 pattern() const { return m_sim.actor.pattern; }
    /** Hidden by a cue that hides the body; a hidden part's branch draws nothing. */
    bool hidden() const { return m_sim.actor.hidden; }
    /** The encounter's contact ledger, which its parts share. */
    const CritterPressure& pressure() const { return m_sim.pressure; }
    /** A point within a move: its frame, the player it is set on and the sounds already given. */
    struct MovePoint {
        f32 frame = 0.0f;       ///< the animation frame; its strikes and shots from it on are due
        s32 target = -1;        ///< the player the move is set on, then its target; -1 for none
        u32 soundsGiven = 0;    ///< as soundsGiven(): the sounds given and the blows spent
        std::optional<f32> yaw; ///< its facing, when the point turns it
    };
    /** Sets it playing move `index` from `point`, held there as a parent's pattern step holds a
     * part's move: not chosen again, its damage areas and the players struck cleared, its
     * smoothed pose and presentation forgotten. For setting up a known point of a move; false
     * when it has no such move or animation. */
    bool setMove(usize index, const MovePoint& point);
    /** Decoded encounters may hold their distinct INIT pose before waking. The
     * ordinary spawn path remains START; these calls do nothing without that policy. */
    void prepareEntrance();
    /** Advance only the optional dormant INIT animation, without choosing moves,
     * damaging players or emitting attack cues. */
    void advanceEntrance(f32 seconds);
    void beginEntrance();
    bool frozen() const { return m_sim.actor.frozenTicks > 0; }
    bool blinded() const { return m_sim.actor.blindTicks > 0; }
    bool curbed() const { return m_sim.actor.curbSeconds > 0; }
    f32 scale() const { return m_sim.actor.scale; }
    s32 moveType() const;
    std::string_view moveName() const;
    std::string form() const;
    const CritterData* data() const;
    ItemArchive* archive();
    /** Node `node`'s world matrix as the body is drawn, its scale keys included, from the part
     * whose branch holds it: for what rides the node, not for what meets the body. */
    std::optional<Mat4> nodeTransform(std::string_view node) const;
    /** Render-only attachment sampled from the same composed root/child pose
     * as draw(). Never use this fractional pose for simulation contacts. */
    std::optional<Mat4> presentedNodeTransform(std::string_view node, f32 alpha) const;
    /** The pose drawn at `alpha` between its last two updates, each part's over its branch. */
    TreePose presentedPose(f32 alpha) const { return composedPresentationPose(alpha); }
    std::optional<Mat4> rootTransform() const;
    /** Animated hit volumes; movement uses only solid nodes plus the root fallback. */
    std::vector<MissileTarget> bodyTargets(bool solidOnly = false) const;
    std::optional<f32> contactDistance(const Vec3& from, const Vec3& to, f32 radius) const;
    bool within(const Vec3& centre, f32 radius) const;
    bool reachedBy(const Vec3& centre, f32 radius, f32 arc, const Vec3& facing) const;
    /** Its shadow on the floor under it, when its type lies one. */
    void drawShadow(RenderDevice& device, const Mat4& clip, const Vec3& eye,
                    const WorldLighting& lighting, f32 presentationAlpha = -1) const;
    /** Its body, and the bar over it when its type hangs one, turned to `camera`. */
    void draw(RenderDevice& device, const Mat4& clip, const WorldLighting& lighting,
              const Texture* frozenTexture = nullptr, const CameraFrame* camera = nullptr,
              const Texture* hitFlash = nullptr, f32 presentationAlpha = -1, bool healthBars = true,
              const SelectionHighlight* highlight = nullptr) const;
    /** The GMETER bar's placement and its nodes' matrices, while it hangs over the body. */
    std::optional<std::pair<Mat4, std::vector<Mat4>>> meterPose(const CameraFrame* camera,
                                                                f32 presentationAlpha = -1) const;
    std::vector<CombatBlow> takeBlows();
    std::vector<CombatGrab> takeGrabs();
    std::vector<CombatLoss> takeLosses();
    std::vector<CombatCue> takeCues();
    std::vector<CombatSpew> takeSpews();
    std::vector<CombatShot> takeShots();
    std::vector<CombatArenaActivation> takeArenaActivations();

private:
    friend class Critters;
    static constexpr usize kPlayerSlots = 4;
    static constexpr f32 kAngerMemory = 15.0f;
    struct PlayerDamage {
        f32 dealt = 0;
        f32 received = 0;
        f32 dealtTime = 0;
        f32 receivedTime = 0;
        bool operator==(const PlayerDamage&) const = default;
        friend void visitNativeState(NativeStateDigest& digest, const PlayerDamage& state) {
            digest.fields<4>(state);
        }
    };
    struct Target {
        s32 player = -1;
        f32 distance = 0;
        f32 score = 0;
        f32 inverseAnger = 1;
        Vec2 direction{0}; ///< horizontal direction captured with distance by CalcTarget
        bool operator==(const Target&) const = default;
        friend void visitNativeState(NativeStateDigest& digest, const Target& state) {
            digest.fields<5>(state);
        }
    };
    enum class State : u8 { Inactive, Active, Dying };
    /** One of the four timed waits (unk4E0 and timed): whose blows wait, and for how long. */
    struct HitWait {
        s32 key = 0;
        f32 seconds = 0;
        bool operator==(const HitWait&) const = default;
        friend void visitNativeState(NativeStateDigest& digest, const HitWait& state) {
            digest.fields<2>(state);
        }
    };
    static constexpr usize kHitWaits = 4;
    struct HitNode {
        f32 health = 0;
        s32 flashTicks = 0;
        bool broken = false;
        std::optional<NodePose> heldPose;
        bool operator==(const HitNode&) const = default;
        friend void visitNativeState(NativeStateDigest& digest, const HitNode& state) {
            const auto& [health, flashTicks, broken, heldPose] = state;
            digest.values(health, flashTicks, broken, heldPose.has_value());
            if (heldPose) {
                digest.fields<4>(*heldPose);
            }
        }
    };
    struct Actor {
        State state = State::Inactive;
        bool hidden = false;
        bool forcedPattern = false;
        bool childrenIntact = true;
        bool smoothValid = false;
        CombatantAssets* stock = nullptr;
        const CritterData* definition = nullptr;
        const Combatant* parent = nullptr;
        std::optional<usize> branch;
        f32 health = 0.0f;
        f32 burnGap = 0;
        /** Whose blows it holds off, a head's in its own; they run out with game time, the
         * heads' counted by their body. */
        std::array<HitWait, kHitWaits> hitWaits{};
        f32 maxHealth = 1.0f;
        Vec3 position{0.0f, 0.0f, 0.0f};
        struct Floor {
            s32 object = -1;
            Vec3 local{0};
            bool operator==(const Floor&) const = default;
            friend void visitNativeState(NativeStateDigest& digest, const Floor& state) {
                digest.fields<2>(state);
            }
        };
        std::optional<Floor> floor;
        f32 yaw = 0.0f;
        f32 initialYaw = 0.0f;
        Vec3 homePosition{0.0f}; ///< floor-space home anchor, independent of current position
        Vec3 initialRoot{0.0f};  ///< geometry's saved base, distinct from an explicit roaming home
        /** How far along the ground from home its last step would have taken it, by the
         * original's fast length, before its territory took it back (+0x4ac); nought until a
         * boss first steps, and never set for the great ones. */
        f32 homeDistance = 0.0f;
        Vec3 push{0.0f, 0.0f, 0.0f};
        s32 target = -1;
        f32 targetDistance = 100000.0f;
        f32 targetYaw = 0; ///< family facing when this update's target roster was gathered
        std::vector<Target> targets;
        std::array<PlayerDamage, kPlayerSlots> playerDamage{};
        s32 move = -1;       ///< the move playing
        s32 moveTarget = -1; ///< player locked by MoveSetup, independent of the fresh roster
        s32 pattern = -1;
        f32 finishedSeconds = 0.0f;
        f32 age = 0.0f;
        std::vector<f32> moveTimes;
        std::vector<f32> patternTimes;
        usize patternStep = 0;
        std::vector<s32> struckThisMove; ///< players already hurt by the move playing
        std::vector<CritterArea> areas;
        std::vector<Mat4> arenaAnchors;
        std::vector<CombatArenaTarget> arenaTargets;
        CritterPatrol patrol;     ///< its round of the lookouts, while it has one
        s32 lastArenaTarget = -1; ///< position in the collected stage roster, not the item id
        f32 hurtPending = 0.0f;
        u32 hurtFlags = 0;
        Vec3 hurtDirection{0.0f, 0.0f, 0.0f};
        f32 roarOwed = 0.0f; ///< damage taken toward the next roar
        f32 sinceHurt = 0.0f;
        s32 flashTicks = 0;
        const CombatEffectDefinition* skin = nullptr;
        f32 skinAge = 0;
        std::vector<HitNode> hitNodes;
        struct ModelReplacement {
            usize node = 0;
            TreeModel* resource = nullptr; ///< shared draw cache, not simulation state
            bool operator==(const ModelReplacement&) const = default;
            friend void visitNativeState(NativeStateDigest& digest, const ModelReplacement& state) {
                const auto& [node, resource] = state;
                digest.value(node);
                digest.resource(resource);
            }
        };
        std::vector<ModelReplacement> modelReplacements;
        f32 alpha = 1.0f;
        Color tint = Color::white();
        f32 scale = 1.0f;
        f32 shrink = 1.0f;       ///< the enemy shrinkers' scale on top of its own
        s32 frozenTicks = 0;     ///< a legend item's: it stands still this long
        s32 blindTicks = 0;      ///< new moves cannot aim; eligibility and attacks continue
        f32 curbSeconds = 0.0f;  ///< over nought, its curbed attacks are refused
        bool held = false;       ///< keeps to its stance between moves
        bool roarWanted = false; ///< roars as soon as it may
        bool moveEffect = false; ///< an emitted effect needs cancellation on the next move
        bool moveDone = false;
        u32 soundsGiven = 0; ///< bits: the move's sound, its second, each strike's, the blows spent
        bool arenaCollected = false;
        s32 shotFrame = -1;
        std::optional<Vec3> attackTarget; ///< captured by a targeted-area move, not a homing point
        std::optional<Vec3> stepTarget;   ///< latest ready-step target, retained if sight is lost
        std::optional<Vec3> patrolAim;    ///< the lookout it makes for this update
        s32 grabbed = -1;
        s32 grabMove = -1;
        std::string grabNode;
        Vec3 grabOffset{0};
        AnimationPlayer player;
        TreePose pose;
        TreePose smooth;
        struct Presentation {
            bool valid = false;
            State state = State::Inactive;
            u64 generation = 0;
            u32 sequence = 0;
            Vec3 position{0};
            f32 yaw = 0;
            f32 frame = 0;
            TreePose pose;
            friend void visitNativeState(NativeStateDigest& digest, const Presentation& state) {
                digest.fields<8>(state);
            }
        } presentation;
        struct Attachment {
            AnimationPlayer player;
            TreePose pose;
            Mat4 world{1}; ///< fixed world parent when ADDA does not follow a node
            f32 previousFrame = 0;
            u64 previousGeneration = 0;
            friend void visitNativeState(NativeStateDigest& digest, const Attachment& state) {
                digest.fields<5>(state);
            }
        };
        std::vector<Attachment> attachments;
        CombatantGaze gaze;     ///< the turn of its head and eyes to its target
        MoveNodeTrail moveNode; ///< where the node its move strikes with went
        bool equalLocal(const Actor& other) const;
    };

    /** Native value state. Assets and draw caches remain in CombatantAssets. */
    struct Simulation {
        Actor actor;
        u64 incarnation = 0;
        usize childCount = 0;
        s32 id = -1;
        const WorldCollision* collision = nullptr;
        const HazardSurfaces* hazards = nullptr;
        EnemyScales scales;
        char realm = 'G';
        bool fullHarm = false;
        CritterPressure pressure;
        std::minstd_rand arenaRandom;
        std::vector<CombatCue> cues;
        std::vector<CombatGrab> grabs;
        std::vector<CombatSpew> spews;
        std::vector<CombatShot> shots;
        std::vector<CombatArenaActivation> arenaActivations;
        std::vector<CombatTrample> tramples;
        std::vector<CombatantRam> rams;
        std::vector<CombatPush> pushes;
        std::vector<CombatBlow> blows;
        std::vector<CombatLoss> losses;
        /** Includes prior incarnations whose queued shots still borrow definitions. */
        std::vector<std::weak_ptr<const u8>> assets;
    };

public:
    class LocalSnapshot {
        friend class Combatant;
        Simulation m_state;
        std::vector<LocalSnapshot> m_children;
        std::weak_ptr<const u8> m_owner;
        u64 m_epoch = 0;
    };
    /** Capture only at a tick boundary, after borrowed contact lists are released. */
    bool saveLocal(LocalSnapshot& snapshot) const;
    bool canRestoreLocal(const LocalSnapshot& snapshot) const;
    /** Exact native values under this owner, including inactive state, queued
     * outputs and all current children. Retained unused child storage is a cache. */
    bool equalLocal(const LocalSnapshot& left, const LocalSnapshot& right) const;
    bool restoreLocal(const LocalSnapshot& snapshot);
    /** Canonical native state of an ownership root and all of its current children.
     * Borrowed resources require semantic bindings; parent links use tree structure. */
    bool appendNativeDigest(NativeStateDigest& digest) const;
    bool appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& snapshot) const;

private:
    static void appendSimulationDigest(NativeStateDigest& digest, const Simulation& state,
                                       const Combatant* expectedParent);
    bool appendNativeDigest(NativeStateDigest& digest, const Combatant* expectedParent) const;
    bool appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& snapshot,
                           const Combatant* expectedParent) const;
    void restoreLocalValues(const LocalSnapshot& snapshot);
    bool startMove(Actor& critter, usize index, bool recordUse = true);
    void updateActor(s32 ticks, f32 seconds, std::span<const EnemyView> players,
                     std::span<const Combatant> peers, bool timeStopped);
    /** Whether it dies by a held death, playing `move`: a DEATH with a hold, after which it
     * goes (CritterBossAI's DEATH branch, 0x8003a05c-0x8003a0cc). */
    static bool holdsDeath(const Actor& critter, const MoveDefinition* move);
    /** Whether the hold of a finished move runs out by the end of an update of `seconds`. */
    static bool holdRunsOut(const Actor& critter, f32 seconds);
    void rememberFloor();
    /** What it deals of `amount`: half while shrunk, unless it is a boss. */
    f32 dealt(f32 amount) const;
    bool spawnActor(CombatantAssets& stock, const CritterData& definition, s32 id,
                    const Vec3& position, f32 yaw, const WorldCollision* collision,
                    const EnemyScales& scales, char realm);
    void updateChildren(s32 ticks, f32 seconds, std::span<const EnemyView> players);
    static void updateHitFlashes(Actor& actor, s32 ticks);
    /** Turns its head and eyes to its target on top of the pose (CritterLookAtPlayer): not
     * at all through its entrance, and back to the animation while it dies, holds its head
     * to a move, is frozen or blinded. A head with no target of its own takes the body's. */
    static void aimGaze(Actor& critter, f32 seconds, std::span<const EnemyView> players);
    void inheritBodyPose();
    void synchronizeChild();
    void collectChildEvents(Combatant& part);
    f32 hurtActor(const EnemyHit& hit);
    f32 damageNode(s32 index, f32 amount, u32 flags);
    static bool nodeAvailable(const Actor& actor, std::string_view name);
    static bool nodeRemoved(const Actor& actor, usize node);
    static void holdBrokenPoses(Actor& actor);
    static void drawNodeState(const Actor& actor, const Texture* flash);
    static void drawBrokenModels(const Actor& actor, RenderDevice& device, const Mat4& clip,
                                 const WorldLighting& lighting, const Texture* frozen,
                                 const Texture* flash, const Mat4& placement, const TreePose& pose);
    void capturePresentation();
    static TreePose smoothPose(const Actor& actor);
    static f32 presentationBlend(const Actor& actor, f32 alpha);
    static TreePose presentationPose(const Actor& actor, f32 alpha);
    TreePose composedPresentationPose(f32 alpha) const;
    static f32 presentationFrame(const Actor& actor, f32 alpha);
    static Mat4 presentationModel(const Actor& actor, f32 alpha);
    std::vector<MissileTarget> ownTargets(bool solidOnly) const;
    void loseHealth(f32 amount);
    void chooseMove(Actor& critter, std::span<const EnemyView> players);
    std::optional<usize> bestMove(const Actor& critter, std::span<const EnemyView> players) const;
    /** The first step move that goes anywhere, for a round of the lookouts with no player in
     * sight (CritterLookForReady's waypoint pick). */
    static std::optional<usize> patrolStep(const Actor& critter);
    /** How a player scores as a target: its distance, doubled unless it lies squarely ahead
     * (CritterCalcTargetScore). */
    static f32 targetScore(const Actor& critter, const Vec3& position);
    /** Native c.pos: the root's rotated TYPE origin, inherited by its child parts. */
    static Vec3 targetingOrigin(const Actor& critter);
    bool choosePatternAttack(Actor& critter, std::span<const EnemyView> players);
    s32 attackTarget(const Actor& critter, const TargetCriteria& criteria,
                     std::span<const EnemyView> players, bool fallback = false) const;
    f32 attackRate(const Actor& critter) const;
    static bool supportsArea(const AttackDefinition& damage, const CombatEffectDefinition* sound);
    /** Starts `damage`'s area on the move's node `node`, or laid at `worldParent`, returning its
     * life. One placed once or dropped to the floor is laid from `moveFrame`, the move's node as
     * the strikes measure it, where given. */
    std::optional<f32> startArea(Actor& critter, s32 id, const AttackDefinition& damage,
                                 std::string_view node,
                                 std::optional<Mat4> worldParent = std::nullopt,
                                 const std::optional<Mat4>& moveFrame = std::nullopt);
    void eruptArena(Actor& critter, s32 id, const AttackDefinition& damage,
                    std::span<const EnemyView> players);
    void updateAreas(Actor& critter, s32 id, std::span<const EnemyView> players);
    /** Whether a legend item's curb keeps the move from it. */
    static bool curbedMove(const Actor& critter, const MoveDefinition& move);
    /** Sets off sound record `index` (and what it links to) at `position`. */
    void cue(Actor& critter, s32 id, s32 index, const Vec3& position,
             std::optional<std::string_view> node = std::nullopt,
             const AttackDefinition* damage = nullptr, std::optional<s32> player = std::nullopt);

    /** Catches or lets go of a player with `move`'s grab, catching where `moveFrame`, the
     * move's node as the strikes measure it, turns the grab's offset. */
    void grab(Actor& actor, const MoveDefinition& move, const Mat4& moveFrame,
              const AttackDefinition& damage, bool release, std::span<const EnemyView> players);
    void carryGrab(Actor& actor, std::span<const EnemyView> players);
    /** Lets fly DAMG record `damageIndex` from the origin of `moveFrame`, the move's node as the
     * strikes measure it. */
    void shoot(const Actor& critter, s32 id, const Mat4& moveFrame, s32 damageIndex,
               std::span<const EnemyView> players);
    void plant(const Actor& critter, s32 id, s32 damageIndex);
    /** Strikes with DAMG record `damageIndex`, a blow or a breath from `moveFrame`, the move's
     * node as the strikes measure it. A blow strikes the swarm in its reach `swarmFrames` times:
     * once for each native frame its slot is raised on this update. */
    void strikeWith(Actor& critter, s32 id, const Mat4& moveFrame, s32 damageIndex,
                    std::span<const EnemyView> players, s32 swarmFrames);
    /** Where its simulation places the body's offset origin, TYPE originOffset over the model:
     * what its targeting, its step's contacts and a partless body's volume measure from. */
    static Vec3 bodyOrigin(const Actor& critter);
    /** Where a cue set off at node `node` starts: the drawn node's origin, else the drawn
     * body's offset origin. */
    static Vec3 cuePosition(const Actor& critter, std::string_view node);
    /** Where a part's volume is centred (CritterUpdateColnodes), among `nodes`
     * (simulationNodes): GetWorldMat adds the part's offset to its node's own translation before
     * composing the parents, so the offset lies in the frame the node's parent hands it and the
     * node's own turn never moves it. A root node's lies in the model's frame. Data whose rules
     * keep the node's frame turns it with the node. */
    static Vec3 partCentre(const Actor& critter, const CritterPart& part,
                           const TreePose::RigidNodes& nodes);
    /** Node `node`'s world matrix as drawn, its scale keys included, or the drawn model's
     * without such a node: for what only places a drawn thing or a sound. */
    static Mat4 attachmentTransform(const Actor& critter, std::string_view node);
    /** The shrinkers' scale its body is drawn at: CritterGolemAI's MBTreeSetScale (0x80039A4C)
     * sizes the families that shrink; a boss is drawn whole. */
    static f32 drawnShrink(const Actor& critter);
    /** The scale its body is drawn at, its own and the drawn shrink together. */
    static f32 drawnScale(const Actor& critter);
    /** Where the body is drawn: its root at the floor offset over its anchor, turned by its yaw
     * and sized, its drawn shrink included. */
    static Mat4 modelTransform(const Actor& critter);
    /** Where its simulation places the body: its root at the floor offset over its anchor,
     * turned by its yaw and sized, but whole, as GetWorldMat never reads the draw's scale. */
    static Mat4 simulationModel(const Actor& critter);
    /** DAMG `offset` turned with the body and sized as it is drawn, shrink included, as
     * CritterDoTexmodNode sizes the offsets of what it starts (0x8003D10C-0x8003D154). */
    static Vec3 damageOffset(const Actor& critter, const Vec3& offset);
    /** Whether its rules keep its nodes' scale keys in its simulation (kScaledNodes). */
    static bool scaledNodes(const Actor& critter);
    /** Node `node`'s matrix in the model's space as its simulation composes it: as GetWorldMat
     * (0x800BB614) does, without the nodes' scale keys, which only the draw applies, unless its
     * rules keep them. */
    static Mat4 simulationNode(const Actor& critter, usize node);
    /** Every node's simulationNode, and the frame each hands its children, composed in one
     * pass. */
    static TreePose::RigidNodes simulationNodes(const Actor& critter);
    /** Node `node`'s world matrix in its simulation, or the simulation's model without such a
     * node: what decides contact, reach, where harm lands and where a player is held. */
    static Mat4 simulationTransform(const Actor& critter, std::string_view node);
    /** The node a move with `colnode` strikes from, as CritterMoveSetup picks obj_d0: the node
     * a colnode of two characters or more names, else the fighter's root node c->anim, its
     * tree's root or a head's own (critter.c 1211-1222, 2011, 2164, 3772-3784). None where its
     * rules strike from the model (kModelFallback) or the node is not posed. */
    static std::optional<usize> moveNode(const Actor& critter, std::string_view colnode);
    /** moveNode's world matrix in its simulation, or the simulation's model without one, as
     * GetWorldMat gives worldMoveMatrix (0x8003B1CC): where a move's blow, breath, shot, grab,
     * spew and the area laid on its node measure from, the strikes taking it before the look
     * turns the look nodes. */
    static Mat4 moveNodeTransform(const Actor& critter, std::string_view colnode);
    /** Notes where `move`'s moveNode stands `seconds` on, as CritterMoveSetup does each native
     * frame through GetWorldMat (0x8003B1CC). */
    static void noteMoveNode(Actor& critter, const MoveDefinition& move, f32 seconds);
    void carry(Actor& critter, f32 seconds, const MoveDefinition* move,
               std::span<const EnemyView> players, std::span<const Combatant> peers);
    /** Integrates translation, returning whether it met a player, which holds its turn. */
    bool translate(Actor& critter, f32 seconds, const MoveDefinition* move,
                   std::span<const EnemyView> players, std::span<const Combatant> peers);
    /** Takes `critter` back into its territory from where its step left it, noting how far
     * out that was. */
    static void keepToTerritory(Actor& critter);
    static void rotate(Actor& critter, f32 seconds, const MoveDefinition* move,
                       std::span<const EnemyView> players);
    void chooseTarget(Actor& critter, std::span<const EnemyView> players) const;
    void chooseFamilyTargets(std::span<const EnemyView> players);
    static void selectFirstTarget(Actor& critter);
    static f32 inverseAnger(const Actor& critter, usize player);
    static f32 targetClock(const Actor& critter);
    static void rememberDamage(f32& total, f32& lastTime, f32 now, f32 amount);
    /** `nodes` are its simulationNodes where its type meets them by its parts. */
    bool blockedByItems(Actor& critter, const Vec3& to, const TreePose::RigidNodes& nodes);
    bool blockedBySwarm(Actor& critter, const Vec3& to, const TreePose::RigidNodes& nodes);
    static const EnemyView* viewOf(std::span<const EnemyView> players, s32 player);

    Simulation m_sim;
    /** Retained slots keep native parent/child addresses stable across local rewind. */
    std::vector<std::unique_ptr<Combatant>> m_children;
    std::span<const std::unique_ptr<Combatant>> children() const {
        return std::span{m_children}.first(m_sim.childCount);
    }
    std::span<std::unique_ptr<Combatant>> children() {
        return std::span{m_children}.first(m_sim.childCount);
    }
    /** Borrowed for one update, regenerated by the population before replay. */
    std::span<const CombatantObstacle> m_obstacles;
    std::span<const EnemyBody> m_swarm;
    std::optional<s32> m_partyCount; ///< the console's party size; configuration, not native state
    std::shared_ptr<const u8> m_localOwner = std::make_shared<const u8>(0);
    u64 m_localEpoch = 0;
    /** Actor lifetime/restore fence, independent of ordinary slot reuse. */
    std::shared_ptr<const u8> m_checkpointBinding = std::make_shared<const u8>(0);
};
} // namespace gdl::game
