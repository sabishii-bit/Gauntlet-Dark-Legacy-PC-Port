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
#include "game/party/MeleeGeometry.h"
#include "game/party/MoveStrikes.h"
#include "game/party/PartyCombo.h"
#include "game/party/PlayerArsenal.h"
#include "game/party/TargetAssist.h"
#include "game/party/TurboEmission.h"
#include "game/players/ItemAttack.h"
#include "game/players/MeleeSelection.h"
namespace gdl::game {

class PlayerAttacks {
public:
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
        std::function<void(s32)> hammerImpact{}; // NOLINT(readability-redundant-member-init)
    };
    struct Targets {
        LevelOpponents& opponents;
        LevelFixtures& fixtures;
        FixtureHost& fixtureHost;
        AttackHost& attackHost;
        MultiplayerMode multiplayer = MultiplayerMode::Normal;

        std::span<const PlayerRuntime> players{}; // NOLINT(readability-redundant-member-init)
        s32 occupiedHand = -1;

        const BlowRules* blows = nullptr;
    };
    static const BlowRules& blowRulesOf(const Targets& targets) {
        return targets.blows != nullptr ? *targets.blows : MechanicsFacade::standard();
    }
    void bind(const Resources& resources);
    void clear();
    void forget(usize index, s32 seat);
    void ramBarrels(usize index, std::span<PlayerRuntime> players, const Targets& targets);
    void shieldPotion(usize index, std::span<PlayerRuntime> players);
    void usePotion(usize index, std::span<PlayerRuntime> players);

    void shatterPotion(s32 kind, const Vec3& position);
    void useItemAttack(usize index, std::span<PlayerRuntime> players);
    void showBlock(usize index, f32 taken, f32 left, std::span<PlayerRuntime> players);
    void updateTurbo(usize index, s32 ticks, f32 seconds, std::span<PlayerRuntime> players,
                     const std::function<void(s32, usize)>& help);

    void comboStart(usize index, std::span<PlayerRuntime> players);

    ComboImpact comboImpact(usize flier, usize thrower, f32 blow, const Vec3& from, const Vec3& to,
                            bool autoAttack, std::span<PlayerRuntime> players,
                            const Targets& targets);

    void updateProjectiles(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);

    void glowWeapons(std::span<PlayerRuntime> players, s32 occupiedHand = -1);
    void updateStrikes(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    void updateShields(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);

    std::optional<Vec3> deathContact(usize index, f32 startYaw,
                                     std::span<const PlayerRuntime> players,
                                     const Targets& targets) const;

    std::optional<Vec3> grabDeath(usize index, s32 ticks, bool allowed, f32 startYaw,
                                  std::span<PlayerRuntime> players, const Targets& targets);

    void stopDeathSounds(std::span<PlayerRuntime> players);

    void gatherLoops() const;
    static constexpr f32 kGrabCone = 0.707f;

    static constexpr f32 kHaloTurn = std::numbers::pi_v<f32> / 2;

    void strikeFrameTargets(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    static constexpr f32 kArmourReach = 1.0f;
    static constexpr f32 kFireShieldDamage = 3.0f;
    static constexpr f32 kLightningShieldDamage = 20.0f;

    static constexpr f32 kHitWait = 1.0f;
    void cry(usize index, std::string_view which, std::span<PlayerRuntime> players);
    std::optional<Vec3> aim(const PlayerActor& actor, const Vec3& facing, const Targets& targets,
                            bool fixedFacing = false) const;

    PlayerDeed attackDeed(const PlayerActor& actor, bool strong, const Targets& targets,
                          bool moved = false, s32 chain = 0, std::optional<Vec3> facing = {}) const;

    bool rangedOnly(const PlayerActor& actor, const Targets& targets) const;

    PlayerDeed automaticMeleeDeed(const PlayerActor& actor, const Targets& targets,
                                  const Vec3& facing) const;

    MeleeSense meleeSense(const PlayerActor& actor, bool held, const Targets& targets,
                          std::optional<Vec3> facing = {}) const;

    std::optional<MeleeSelection::Snapshot> meleeAcquisition(const PlayerActor& actor,
                                                             const Targets& targets) const;

    std::optional<std::vector<MeleeGeometry::Target>> meleeGeometry(const PlayerActor& actor,
                                                                    const Targets& targets,
                                                                    f32 movementRadius,
                                                                    bool requireClose = true) const;
    static constexpr f32 kSwingReach = MeleeSelection::kSwingReach;
    static constexpr f32 kStepReach = MeleeSelection::kStepReach;
    static constexpr f32 kHeldReach = MeleeSelection::kHeldReach;
    static constexpr f32 kLowEnemy = 4.0f;
    static constexpr f32 kLowThing = 3.5f;

    static void countEnemyBlow(const Targets& targets, std::span<PlayerRuntime> players, s32 player,
                               BlowSource source, const Enemies& enemies, s32 id, bool stood);
    static void countCritterBlow(const Targets& targets, std::span<PlayerRuntime> players,
                                 s32 player, BlowSource source, const Critters& critters, s32 id,
                                 bool stood);

    static void countBossBlow(const Targets& targets, std::span<PlayerRuntime> players, s32 player,
                              BlowSource source, const BossView& before, const Bosses& bosses);

    static void countGeneratorBlow(const Targets& targets, std::span<PlayerRuntime> players,
                                   s32 player, BlowSource source, const Generators& huts, s32 id,
                                   bool stood);
    void melee(usize index, std::span<PlayerRuntime> players, const Targets& targets);
    const MoveStrikes& strikes() const { return m_strikes; }
    usize shieldCount() const { return m_sim.shields.size(); }

    bool pendingGameplay() const {
        return m_strikes.count() != 0 || !m_sim.items.empty() || !m_sim.potions.empty() ||
               !m_sim.shields.empty();
    }

    f32 meleeDamageOf(usize index, std::span<const PlayerRuntime> players) const;

private:
    friend struct PlayerAttacksTestPeer;
    static constexpr f32 kBlowLift = 0.05f;
    static constexpr f32 kBlowLiftMost = 2.0f;
    static bool damageTarget(const PlayerActor& actor, s32 id, f32 blow, const Vec3& where,
                             std::span<PlayerRuntime> players, const Targets& targets);
    std::shared_ptr<const u8> m_restoreOwner = std::make_shared<const u8>(0);
    u64 m_localEpoch = 0;
    std::optional<s32> deathContactSlot(usize index, f32 startYaw,
                                        std::span<const PlayerRuntime> players,
                                        const Targets& targets) const;
    void beginPotion(const MissileImpact& impact);
    void updatePotions(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);
    void updateItems(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);

    std::vector<MissileImpact>
    advanceProjectileFlights(f32 seconds, std::span<PlayerRuntime> players, const Targets& targets);

    void stepProjectileFlights(f32 seconds, std::span<PlayerRuntime> players,
                               const Targets& targets);
    void dispatchProjectileImpact(
        const MissileImpact& impact, std::span<PlayerRuntime> players, const Targets& targets,
        const std::function<void(const MissileImpact&, f32)>& presentation = {});

    void strikeTarget(const MissileTarget& target, f32 damage, u32 flags, const PlayerActor& owner,
                      std::span<PlayerRuntime> players, const Targets& targets, BlowSource source);

public:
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
        std::vector<s32> blessed;
        bool struck = false;
        template <class D> friend void visitNativeState(D& digest, const PotionBurst& value) {
            digest.template fields<6>(value);
        }
    };
    static void enchantChests(PotionBurst& burst, f32 radius, f32 power, const Targets& targets);
    void healFrom(s32 owner, f32 harm, const Vec3& at, std::span<PlayerRuntime> players,
                  const Targets& targets);
    static constexpr s32 kHealingLevel = 75;
    static constexpr f32 kHealingShare = 0.1f;
    static constexpr f32 kHealingShareALevel = 0.016f;
    static constexpr f32 kHealingOthers = 0.5f;
    static constexpr std::string_view kHealingEffect = "LEVELUP_GRE";
    static void bless(PotionBurst& burst, f32 radius, std::span<const PlayerRuntime> players,
                      const Targets& targets);

    void healHit(s32 owner, u32 flags, f32 credit, const Vec3& at, std::span<PlayerRuntime> players,
                 const Targets& targets);
    std::vector<MissileTarget> projectileTargets(const Targets& targets) const;

    std::vector<MissileTarget> strikeTargets(const Targets& targets) const;

    std::vector<MissileTarget> acquisitionTargets(const Targets& targets) const;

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
        bool contact = false;
    };
    std::optional<MeleeTarget> meleeTarget(const PlayerActor& actor, const Targets& targets,
                                           const Vec3& facing, f32 reach) const;

    std::optional<MeleeTarget> frameTarget(const PlayerActor& actor, const Targets& targets,
                                           const Vec3& heading) const;

    bool armourStrike(usize index, f32 seconds, const MissileTarget& target,
                      std::span<PlayerRuntime> players, const Targets& targets);

    static void chargeBlow(usize index, const MissileTarget& target,
                           std::span<PlayerRuntime> players, const Targets& targets);
    static MeleeSense senseOf(const PlayerActor& actor, bool held, const MeleeTarget& selected);

    static std::optional<MissileTarget>
    meleePlayer(const PlayerActor& actor, const Targets& targets, f32 reach, const Vec3& facing);

    bool strikeSwitch(s32 id, u32 flags);

    bool immuneToMagic(s32 id, const Targets& targets) const;
    void shootPotion(const MissileImpact& impact, std::span<PlayerRuntime> players,
                     const Targets& targets);
    static ItemArchive* moveEffectsOf(usize index, std::span<PlayerRuntime> players);
    ItemArchive* moveEffectArchive(usize index, std::span<PlayerRuntime> players,
                                   std::string_view tree);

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

    struct MoveAttachment {
        usize actor = 0;
        u32 effect = 0;
        u32 strike = 0;
        Mat4 local{1};
        bool bodyParent = false;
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

    static bool creatureStanding(const Targets& targets, s32 id);
    static constexpr f32 kShotMagicShare = 0.8f;
    static constexpr f32 kPotionDamage = 40.0f;

    std::optional<Resources> m_resources;
    MoveStrikes m_strikes;

    struct StrikeEffect {
        u32 strike = 0;
        u32 effect = 0;
        template <class D> friend void visitNativeState(D& digest, const StrikeEffect& value) {
            digest.template fields<2>(value);
        }
    };

public:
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
        u32 damageType = 0;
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
    struct PotionShield {
        usize actor = 0;
        u32 flags = 0;
        u32 effect = 0;
        f32 radius = 0.0f;
        f32 damage = 0.0f;
        f32 secondsLeft = 0.0f;

        struct Mark {
            s32 kind = 0;
            s32 id = 0;
            f32 wait = 0.0f;
            template <class D> friend void visitNativeState(D& digest, const Mark& value) {
                digest.template fields<3>(value);
            }
        };
        std::vector<Mark> marks;
        std::vector<s32> blessed;
        template <class D> friend void visitNativeState(D& digest, const PotionShield& value) {
            digest.template fields<8>(value);
        }
    };

private:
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
    std::span<const ItemArea> itemAreas() const { return m_sim.items; }

    std::span<const StrikeSource> strikeSources() const { return m_sim.strikeSources; }

    std::span<const PotionShield> potionShields() const { return m_sim.shields; }

    class LocalSnapshot {
        friend class PlayerAttacks;
        Simulation m_state;
        MoveStrikes::LocalSnapshot m_strikes;
        const PlayerAttacks* m_owner = nullptr;
        std::weak_ptr<const u8> m_lifetime;
        u64 m_epoch = 0;
    };

    void saveLocal(LocalSnapshot& saved) const;
    bool canRestoreLocal(const LocalSnapshot& saved) const;
    bool restoreLocal(const LocalSnapshot& saved);
    bool appendNativeDigest(NativeStateDigest& digest) const;
    bool appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& saved) const;

private:
    void appendBindingDigest(NativeStateDigest& digest) const;
};
}
