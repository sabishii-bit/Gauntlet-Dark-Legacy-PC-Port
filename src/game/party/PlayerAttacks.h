#pragma once
#include <array>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <span>

#include "engine/core/Types.h"
#include "engine/world/AmbientDimmer.h"

#include "game/camera/CameraShake.h"
#include "game/combat/StrikeHit.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/FixtureHost.h"
#include "game/level/LevelFixtures.h"
#include "game/mechanics/MechanicsFacade.h"
#include "game/party/AttackHost.h"
#include "game/party/AttackTargetId.h"
#include "game/party/MeleeGeometry.h"
#include "game/party/MoveStrikes.h"
#include "game/party/PlayerArsenal.h"
#include "game/party/TargetAssist.h"
#include "game/party/TurboEmission.h"
#include "game/players/ItemAttack.h"
#include "game/players/MeleeSelection.h"
namespace gdl::game {
/** Resolves player attacks against level targets and owns their transient effects.
 * Arsenal owns projectile models; TurboMove owns per-player timelines. This component
 * connects animation actions to world hits, with no scene or retained party span.
 * Clear before releasing its borrowed effect store, arsenal, figures or archives. */
class PlayerAttacks {
public:
    /** A charge's contact margin past the width its movement meets a thing by: the footprint
     * for a Legends level's own fixtures, the whole width for the level's other items. The
     * breakable walls are touched this margin past the footprint too, though the walls hold
     * the body its whole width off (PlayerActor::travel's wall sphere); how near the original's
     * charge meets them is unread. The swarm and great ones it strikes are found as the frame's
     * target instead (strikeFrameTargets). */
    static constexpr f32 kRamReach = 0.3f;
    struct Resources {
        RenderDevice& device;
        const ClassDataSet& classes;
        LevelWorld& world;
        ItemArchive& weapons;
        EffectTrees& effects;
        LevelSoundscape& audio;
        SoundPlayer* sounds;
        PlayerArsenal& arsenal;
        AmbientDimmer& dimmer;
        CameraShake* shake = nullptr;
        const MultiplayerMode* multiplayer = nullptr;
        f32 acquisitionCone = TargetAssist::kFacingDot;
        std::function<void(s32)>
            hammerImpact{}; // NOLINT(readability-redundant-member-init): preserve aggregate callers
    };
    struct Targets {
        LevelOpponents& opponents;
        LevelFixtures& fixtures;
        FixtureHost& fixtureHost;
        AttackHost& attackHost; ///< one player's blows on another, and hits that rumble
        MultiplayerMode multiplayer = MultiplayerMode::Normal;
        // Preserve world-only aggregate callers on compilers warning about omitted fields.
        std::span<const PlayerRuntime> players{}; // NOLINT(readability-redundant-member-init)
        s32 occupiedHand = -1;                    ///< a relic replaces this player's weapon glow
        /** The additive mechanics' rules about blows; the original's when null. */
        const BlowRules* blows = nullptr;
    };
    static const BlowRules& blowRulesOf(const Targets& targets) {
        return targets.blows != nullptr ? *targets.blows : MechanicsFacade::standard();
    }
    void bind(const Resources& resources);
    void clear();
    void ramBarrels(usize index, std::span<PlayerRuntime> players, const Targets& targets);
    void shieldPotion(usize index, std::span<PlayerRuntime> players);
    void usePotion(usize index, std::span<PlayerRuntime> players);
    /** A broken world pickup, not a cast by any member of the party. */
    void shatterPotion(s32 kind, const Vec3& position);
    void useItemAttack(usize index, std::span<PlayerRuntime> players);
    void showBlock(usize index, f32 taken, f32 left, std::span<PlayerRuntime> players);
    void updateTurbo(usize index, s32 ticks, f32 seconds, std::span<PlayerRuntime> players,
                     const std::function<void(s32, usize)>& help);
    /** The combo's start (StartComboFX, pmotion.c 3173): the sphere of the weapons archive
     * tinted the partner's colour and lit in it, and the burst of the grabber's own colour,
     * about the grabber. */
    void comboStart(usize index, std::span<PlayerRuntime> players);
    /** A flier or charger against what its step from `from` to `to`, its collision centres,
     * meets: each barrel, wall, rock and generator its body touches takes `blow` once a flight,
     * knocked down (PlayerMotion_HitTarget, pmotion.c 1302); of the swarm, the great ones and
     * the boss only the step's pick is struck (PlayerCollideItems, pmotion.c 1365), unless it
     * still waits for the flier, and each attempt holds it a second. The thrower's combo-hit row
     * bursts where a blow is answered. True when what it met turns it: a thing it struck, or a
     * great one or boss. */
    bool comboImpact(usize flier, usize thrower, f32 blow, const Vec3& from, const Vec3& to,
                     std::span<PlayerRuntime> players, const Targets& targets);
    /** The pick comboImpact strikes on that step, as it stands before the strike: one of the
     * swarm, a great one or the boss's body or head, waiting for the flier or not. */
    std::optional<AttackTargetId> comboContact(usize flier, const Vec3& from, const Vec3& to,
                                               std::span<const PlayerRuntime> players,
                                               const Targets& targets) const;
    /** Missiles, potion waves and item attacks fly on; first the elemental weapons' glow is
     * set at each hand for the frame. */
    void updateProjectiles(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    /** The elemental weapon's glow in each hand (PlayerProcessPowerups, player.c 5749): worn,
     * its element's WEAP_HOLD effect of the costume colour's effects rides the weapon hand at
     * the class's offset and scale for the character's tier; put out with the powerup, or
     * while the right gauntlet, the super shot or the thunder hammer fills the hand. */
    void glowWeapons(std::span<PlayerRuntime> players, s32 occupiedHand = -1);
    void updateStrikes(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    void updateShields(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    /** Queries touching Death without advancing damage, sounds or the held state. */
    std::optional<Vec3> deathContact(usize index, f32 startYaw,
                                     std::span<const PlayerRuntime> players,
                                     const Targets& targets) const;
    /** A halo wearer whose step meets Death first holds him, drawing a point off him a frame,
     * while the way to him from where the step ends lies within the seed cone of the frame's
     * heading and within a quarter turn of `startYaw`, the body's yaw as the step began; where
     * he is while held, else nothing (and the hold let go). `allowed` false lets any hold
     * go. */
    std::optional<Vec3> grabDeath(usize index, s32 ticks, bool allowed, f32 startYaw,
                                  std::span<PlayerRuntime> players, const Targets& targets);
    /** Stops held-drain loops when simulation pauses; a live hold restarts them on resume. */
    void stopDeathSounds(std::span<PlayerRuntime> players);
    /** Complete held-drain desires, once after the entire native tick. */
    void gatherLoops() const;
    static constexpr f32 kGrabCone = 0.707f; ///< how far ahead a new target must lie
    /** How far the way to Death may turn from the body's yaw as its step began for the halo
     * to hold him (PlayerMotion's melee_yaw test, lbl_80347C38). */
    static constexpr f32 kHaloTurn = std::numbers::pi_v<f32> / 2;
    /** The fire and lightning shields harm the frame's target of each bearer, in a charge too,
     * and a charge's shove strikes it when no shield did: the creature its step met ahead or
     * that it stands inside, else the nearest thing ahead when that is a creature, within a
     * unit of its whole width. */
    void strikeFrameTargets(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    static constexpr f32 kArmourReach = 1.0f; ///< past the character's whole width (col_radius)
    static constexpr f32 kFireShieldDamage = 3.0f; ///< a 30 Hz frame, never waiting
    static constexpr f32 kLightningShieldDamage = 20.0f;
    /** How long what the shock, the shove or a combo's flier strikes waits before that member's
     * shock, shove or flier strikes it again: PlayerMotion_DamageTarget's priority for all three
     * (lbl_80347B40). */
    static constexpr f32 kHitWait = 1.0f;
    void cry(usize index, std::string_view which, std::span<PlayerRuntime> players);
    std::optional<Vec3> aim(const PlayerActor& actor, const Vec3& facing, const Targets& targets,
                            bool fixedFacing = false) const;
    /** What the attack buttons ask of a character: a close attack when something is within
     * a swing, or within a step while the stick moves, else a throw. `chain` is how far into
     * a chain of close attacks it is. */
    PlayerDeed attackDeed(const PlayerActor& actor, bool strong, const Targets& targets,
                          bool moved = false, s32 chain = 0, std::optional<Vec3> facing = {}) const;
    /** Conservative ordinary-throw eligibility at every facing. Nearby melee or
     * item substitutions require authoritative resolution, even when automatic
     * melee is disabled or a contact shield suppresses its unpressed attacks. */
    bool rangedOnly(const PlayerActor& actor, const Targets& targets) const;
    /** The selected close target may start a walking body's unpressed quick strike.
     * Movement, input and animation eligibility belong to the caller. */
    PlayerDeed automaticMeleeDeed(const PlayerActor& actor, const Targets& targets,
                                  const Vec3& facing) const;
    /** Where the nearest thing to strike lies (AnimAction's collision bits): a held attack
     * button reaches a unit further. */
    MeleeSense meleeSense(const PlayerActor& actor, bool held, const Targets& targets,
                          std::optional<Vec3> facing = {}) const;
    /** Pointer-free all-bearing selection at fixed feet. It deliberately recomputes
     * a stationary contact instead of retaining the last moving attackStep. Hurt
     * multiplayer remains native-only because its party fallback is not captured. */
    std::optional<MeleeSelection::Snapshot> meleeAcquisition(const PlayerActor& actor,
                                                             const Targets& targets) const;
    /** Complete nearby cylinder context for bounded moving acquisition. Refuses
     * unsupported geometry instead of silently omitting a possible target. */
    std::optional<std::vector<MeleeGeometry::Target>> meleeGeometry(const PlayerActor& actor,
                                                                    const Targets& targets,
                                                                    f32 movementRadius,
                                                                    bool requireClose = true) const;
    static constexpr f32 kSwingReach = MeleeSelection::kSwingReach;
    static constexpr f32 kStepReach = MeleeSelection::kStepReach;
    static constexpr f32 kHeldReach = MeleeSelection::kHeldReach;
    static constexpr f32 kLowEnemy = 4.0f; ///< the height under which an enemy is short
    static constexpr f32 kLowThing = 3.5f; ///< and anything else
    /** A blow of `source` landed for `player` does for their run of close blows
     * (`MeleeStreak`) what the mechanics say: on an enemy only one taller than the short
     * (hht > 2); a kill is one that stood (`stood`) and stands no more, and the original's
     * telling blow one that killed or that the body was not standing to take. */
    static void countEnemyBlow(const Targets& targets, std::span<PlayerRuntime> players, s32 player,
                               BlowSource source, const Enemies& enemies, s32 id, bool stood);
    static void countCritterBlow(const Targets& targets, std::span<PlayerRuntime> players,
                                 s32 player, BlowSource source, const Critters& critters, s32 id,
                                 bool stood);
    /** A blow a sleeping boss does not take, or the last, is the original's telling one. */
    static void countBossBlow(const Targets& targets, std::span<PlayerRuntime> players, s32 player,
                              BlowSource source, const BossView& before, const Bosses& bosses);
    /** A blow on generator `id`, destroyed when it `stood` and stands no more. */
    static void countGeneratorBlow(const Targets& targets, std::span<PlayerRuntime> players,
                                   s32 player, BlowSource source, const Generators& huts, s32 id,
                                   bool stood);
    void melee(usize index, std::span<PlayerRuntime> players, const Targets& targets);
    const MoveStrikes& strikes() const { return m_strikes; }
    usize shieldCount() const { return m_sim.shields.size(); }
    /** Persistent outgoing damage not owned by ordinary-opponent replay. A
     * completed player action can leave these areas active for later ticks. */
    bool pendingGameplay() const {
        return m_strikes.count() != 0 || !m_sim.items.empty() || !m_sim.potions.empty() ||
               !m_sim.shields.empty();
    }

    /** Native base damage used to prepare the same visual strike descriptors. */
    f32 meleeDamageOf(usize index, std::span<const PlayerRuntime> players) const;

private:
    friend struct PlayerAttacksTestPeer;
    std::shared_ptr<const u8> m_restoreOwner = std::make_shared<const u8>(0);
    u64 m_localEpoch = 0;
    std::optional<s32> deathContactSlot(usize index, f32 startYaw,
                                        std::span<const PlayerRuntime> players,
                                        const Targets& targets) const;
    void beginPotion(const MissileImpact& impact);
    void updatePotions(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    void updateItems(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    /** Flies the party's weapons one step, lets those still flying bring down the scenery
     * they pass, and returns the impacts the step took. */
    std::vector<MissileImpact>
    advanceProjectileFlights(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    /** One flight step of the party's weapons against what a blow can strike, the potion
     * bottles lying about, the inert stops and the standing players. */
    void stepProjectileFlights(f32 seconds, std::span<PlayerRuntime> players,
                               const Targets& targets);
    void dispatchProjectileImpact(
        const MissileImpact& impact, std::span<PlayerRuntime> players, const Targets& targets,
        const std::function<void(const MissileImpact&, f32)>& presentation = {});
    /** A blow of `source` on whatever `target` is: the mechanics say whether it builds the
     * owner's run and whether a generator takes it. */
    void strikeTarget(const MissileTarget& target, f32 damage, u32 flags, const PlayerActor& owner,
                      std::span<PlayerRuntime> players, const Targets& targets, BlowSource source);

public:
    /** An item attack under way (a powerup's breath, say), and what it has hit. */
    struct ItemArea {
        ItemAttack attack;
        usize actor = 0;
        u32 effect = 0;
        f32 elapsed = 0;
        f32 lifetime = 1;
        bool pojoTurbo = false;
        std::vector<s32> hit;
        template <class D> friend void visitNativeState(D& digest, const ItemArea& value) {
            digest.template fields<7>(value);
        }
    };

private:
    struct PotionBurst {
        MissileImpact impact;
        f32 elapsed = 0;
        f32 duration = 1;
        std::vector<s32> hit;
        std::vector<s32> blessed; ///< what its caster's class perk has reached
        bool struck = false;      ///< whether it has harmed anything
        template <class D> friend void visitNativeState(D& digest, const PotionBurst& value) {
            digest.template fields<6>(value);
        }
    };
    static void enchantChests(PotionBurst& burst, f32 radius, f32 power, const Targets& targets);
    void healFrom(s32 owner, f32 harm, const Vec3& at, std::span<PlayerRuntime> players,
                  const Targets& targets);
    static constexpr s32 kHealingLevel = 75;   ///< from here magic heals as it harms
    static constexpr f32 kHealingShare = 0.1f; ///< of the harm, to the caster
    static constexpr f32 kHealingShareALevel = 0.016f;
    static constexpr f32 kHealingOthers = 0.5f; ///< of that, to the others near
    static constexpr std::string_view kHealingEffect = "LEVELUP_GRE"; ///< FX_HEALENEMY
    static void bless(PotionBurst& burst, f32 radius, std::span<const PlayerRuntime> players,
                      const Targets& targets);
    /** A DMG_HEAL hit feeds its dealer the target family's credited damage, not health loss. */
    void healHit(s32 owner, u32 flags, f32 credit, const Vec3& at, std::span<PlayerRuntime> players,
                 const Targets& targets);
    std::vector<MissileTarget> projectileTargets(const Targets& targets) const;
    /** What a thrown weapon or a burst can strike: the targets and shootable switches. */
    std::vector<MissileTarget> strikeTargets(const Targets& targets) const;
    /** Shared melee/ranged acquisition geometry; excludes cover without removing its collider. */
    std::vector<MissileTarget> acquisitionTargets(const Targets& targets) const;
    /** A same-step swarm contact precedes a fresh weighted acquisition query. */
    static std::optional<MissileTarget>
    contactEnemy(const PlayerActor& actor, const Targets& targets, const Vec3& facing, f32 range);
    static std::optional<MissileTarget> contactSeed(const PlayerActor& actor,
                                                    const Targets& targets, bool stationary);
    static MeleeSelection::Target meleeCandidate(const PlayerActor& actor,
                                                 const MissileTarget& body);
    static MeleeSelection::Contact meleeContact(const PlayerActor& actor, const MissileTarget& body,
                                                const Targets& targets);
    struct MeleeQuery {
        MeleeSelection::Snapshot selection;
        std::vector<MissileTarget> bodies;
    };
    MeleeQuery meleeQuery(const PlayerActor& actor, const Targets& targets,
                          std::optional<Vec3> facing) const;
    struct MeleeTarget {
        MissileTarget body;
        f32 distance = 0;
        bool contact = false; ///< met by the step, not found by the fresh search
    };
    std::optional<MeleeTarget> meleeTarget(const PlayerActor& actor, const Targets& targets,
                                           const Vec3& facing, f32 reach) const;
    /** PlayerMotion's one PlayerGetTarget a frame along `heading`, seeded from the step the
     * frame's motion kept, when it is a creature within a unit of the whole width. */
    std::optional<MeleeTarget> frameTarget(const PlayerActor& actor, const Targets& targets,
                                           const Vec3& heading) const;
    /** Bearer `index`'s fire or lightning shield against `target`, its frame's target; whether
     * it struck, which leaves the frame's shove nothing. */
    bool armourStrike(usize index, f32 seconds, const MissileTarget& target,
                      std::span<PlayerRuntime> players, const Targets& targets);
    /** Charger `index`'s shove against `target`, its frame's target (pmotion.c 1698-1702). */
    void chargeBlow(usize index, const MissileTarget& target, std::span<PlayerRuntime> players,
                    const Targets& targets);
    static MeleeSense senseOf(const PlayerActor& actor, bool held, const MeleeTarget& selected);
    /** Player melee is a forward-cone fallback, never displacing an enemy or item. */
    static std::optional<MissileTarget>
    meleePlayer(const PlayerActor& actor, const Targets& targets, f32 reach, const Vec3& facing);
    /** Sets off the switch a strike hit, unless it was only gas; true when it was one. The
     * switches are numbered on past their own span, up to the players' end. */
    bool strikeSwitch(s32 id, u32 flags);
    /** What magic leaves alone: every barrel but one that holds something, everything from the
     * rocks to the players (the walls, switches, inert stops, bottles, chests and statues), and
     * an imported fixture that cannot be harmed or shrugs magic off. */
    bool immuneToMagic(s32 id, const Targets& targets) const;
    void shootPotion(const MissileImpact& impact, std::span<PlayerRuntime> players,
                     const Targets& targets);
    static ItemArchive* moveEffectsOf(usize index, std::span<PlayerRuntime> players);
    ItemArchive* moveEffectArchive(usize index, std::span<PlayerRuntime> players,
                                   std::string_view tree);
    /** One strike of `index`'s class, set going where the character stands, or at `at`. */
    void fireStrike(usize index, s32 strikeIndex, std::span<PlayerRuntime> players,
                    std::optional<Vec3> at = std::nullopt,
                    std::optional<usize> occurrence = std::nullopt);
    struct StrikeEvents {
        std::function<std::optional<u32>(ItemArchive&, std::string_view, const Vec3&,
                                         const EffectTrees::Setting&)>
            tree;
        std::function<std::optional<u32>(ItemArchive&, const ParticleDescriptor&, u32)> particle;
        std::function<void(usize, usize, std::string_view)> sound;
        std::function<void()> shake;
    };
    std::optional<TurboEmission::Strike> prepareStrike(usize index, s32 strikeIndex,
                                                       std::span<PlayerRuntime> players,
                                                       std::optional<Vec3> at = std::nullopt);
    bool applyStrike(usize index, const TurboEmission::Strike& prepared,
                     std::span<PlayerRuntime> players, std::optional<usize> occurrence,
                     const StrikeEvents& events, std::optional<Vec3> at = std::nullopt);
    u32 startParticles(usize index, const TurboEmission::Particle& emission, u32 parent,
                       std::span<PlayerRuntime> players, const StrikeEvents& events);
    void stepTurbo(usize index, s32 ticks, f32 seconds, std::span<PlayerRuntime> players,
                   const TurboMove::Events& events,
                   const std::function<void(std::string_view)>& cry);
    void updateParticles(std::span<PlayerRuntime> players);
    void updateMoveAttachments(std::span<PlayerRuntime> players);
    /** Stationary effects parented to the caster by DoPlyrSfx, with their area carrier. */
    struct MoveAttachment {
        usize actor = 0;
        u32 effect = 0;
        u32 strike = 0;
        Mat4 local{1};
        bool bodyParent = false; ///< SFXX 1 bypasses the first animated node
        template <class D> friend void visitNativeState(D& digest, const MoveAttachment& value) {
            digest.template fields<5>(value);
        }
    };
    struct ParticleEffect {
        usize actor = 0;
        u32 effect = 0;
        u32 parent = 0;
        std::string node;
        Vec3 offset{0.0f};
        template <class D> friend void visitNativeState(D& digest, const ParticleEffect& value) {
            digest.template fields<5>(value);
        }
    };
    void presentStrikeHit(usize index, const MoveStrike& row, const Vec3& at,
                          std::span<PlayerRuntime> players, bool sound = true);
    static bool isCreature(s32 id);
    /** Whether a creature target is still up: a shield's kill is told by it going down. */
    static bool creatureStanding(const Targets& targets, s32 id);
    static constexpr f32 kShotMagicShare = 0.8f; ///< of a shot bottle's magic (lbl_80346310)
    static constexpr f32 kPotionDamage = 40.0f;  ///< start_magic's

    std::optional<Resources> m_resources;
    MoveStrikes m_strikes;
    /** The effect that goes along with a strike that flies. */
    struct StrikeEffect {
        u32 strike = 0;
        u32 effect = 0;
        template <class D> friend void visitNativeState(D& digest, const StrikeEffect& value) {
            digest.template fields<2>(value);
        }
    };

public:
    /** Whose strike a number is, and which of their class's, for what it shows on a hit. */
    struct StrikeSource {
        u32 strike = 0;
        usize actor = 0;
        s32 row = -1;
        struct Contact {
            s32 target = -1;
            f32 remaining = 0;
            template <class D> friend void visitNativeState(D& digest, const Contact& value) {
                digest.template fields<2>(value);
            }
        };
        std::vector<Contact> contacts;
        MultiplayerMode multiplayer = MultiplayerMode::Normal;
        u32 damageType = 0; ///< reflection can spend a launched strike's pass-through
        template <class D> friend void visitNativeState(D& digest, const StrikeSource& value) {
            digest.template fields<6>(value);
        }
    };

private:
    std::vector<StrikeHit> advanceStrikes(f32 seconds, std::span<PlayerRuntime> players);
    std::vector<MissileTarget> strikeContacts(const StrikeHit& hit, const StrikeSource& source,
                                              const Targets& targets) const;
    void dispatchStrikeHit(const StrikeHit& hit, std::span<PlayerRuntime> players,
                           const Targets& targets);
    void finishStrikes();

public:
    /** A potion shield up about its bearer (by party index): a potion's magic ringing a
     * character, going about with them and harming what it touches, every so often, until it
     * is spent. */
    struct PotionShield {
        usize actor = 0;
        u32 flags = 0;
        u32 effect = 0;
        f32 radius = 0.0f;
        f32 damage = 0.0f;
        f32 secondsLeft = 0.0f;
        /** What it has struck and how long until it may strike that again: a swarm body or an
         * item after a hit of more than two, a great one or the boss after any; no ring strikes
         * an item another ring waits on. */
        struct Mark {
            s32 kind = 0;
            s32 id = 0;
            f32 wait = 0.0f;
            template <class D> friend void visitNativeState(D& digest, const Mark& value) {
                digest.template fields<3>(value);
            }
        };
        std::vector<Mark> marks;
        std::vector<s32> blessed; ///< what its bearer's class perk has reached
        template <class D> friend void visitNativeState(D& digest, const PotionShield& value) {
            digest.template fields<8>(value);
        }
    };

private:
    /** Live gameplay values; borrowed artwork and scene services stay in Resources. */
    struct Simulation {
        std::vector<ItemArea> items;
        std::vector<PotionBurst> potions;
        std::vector<MoveAttachment> moveAttachments;
        std::vector<ParticleEffect> particleEffects;
        std::vector<StrikeEffect> strikeEffects;
        std::vector<StrikeSource> strikeSources;
        std::vector<PotionShield> shields;
        std::array<std::optional<FrameEventEmitter>, FrameEventEmitter::kNoSeat> deathSounds;
        template <class D> friend void visitNativeState(D& digest, const Simulation& value) {
            digest.template fields<8>(value);
        }
    } m_sim;

public:
    /** The item attacks under way, oldest first. */
    std::span<const ItemArea> itemAreas() const { return m_sim.items; }
    /** Each live strike's owner and the targets it has struck lately, oldest first. */
    std::span<const StrikeSource> strikeSources() const { return m_sim.strikeSources; }
    /** The potion shields up, oldest first, each with what it has struck and how long until
     * it may strike that again. */
    std::span<const PotionShield> potionShields() const { return m_sim.shields; }

    class LocalSnapshot {
        friend class PlayerAttacks;
        Simulation m_state;
        MoveStrikes::LocalSnapshot m_strikes;
        const PlayerAttacks* m_owner = nullptr;
        std::weak_ptr<const u8> m_lifetime;
        u64 m_epoch = 0;
    };
    /** Same bound owner only. Effects, projectiles, participants and hit targets
     * belong to the enclosing scene history and must rewind alongside this value. */
    void saveLocal(LocalSnapshot& saved) const;
    bool canRestoreLocal(const LocalSnapshot& saved) const;
    bool restoreLocal(const LocalSnapshot& saved);
    bool appendNativeDigest(NativeStateDigest& digest) const;
    bool appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& saved) const;

private:
    void appendBindingDigest(NativeStateDigest& digest) const;
};
} // namespace gdl::game
