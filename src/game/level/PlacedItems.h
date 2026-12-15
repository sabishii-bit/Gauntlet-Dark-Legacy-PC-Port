#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/assets/AssetScope.h"
#include "engine/assets/ItemArchive.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/world/AnimationPlayer.h"
#include "engine/world/ParticleField.h"
#include "engine/world/TextureAnimator.h"
#include "engine/world/TreeModel.h"
#include "engine/world/TreeParticles.h"
#include "engine/world/TreePose.h"
#include "engine/world/WorldCollision.h"
#include "engine/world/WorldLighting.h"

#include "game/players/MagicPerks.h"

namespace gdl::game {
class NativeStateResources;
struct CodePlacedSpecial;

/** A character who can pick things up: where they stand and how big they are. */
struct Collector {
    Vec3 position{0.0f, 0.0f, 0.0f};
    f32 radius = 0.75f; ///< how far its touch reaches sideways
    f32 height = 1.0f;  ///< slack over an item's height up or down: half the toucher's height
};

/** Something a collector touched this update. */
struct Pickup {
    usize item = 0;
    usize collector = 0; ///< which of the collectors touched it
    s32 subtype = 0;
    s32 realm = -1;      ///< for a crystal, the realm it counts towards
    s32 amount = 0;      ///< how much of it there is: gold, keys, health and so on
    u32 flags = 0;       ///< its record's properties: a potion's kind, a powerup's which
    f32 strength = 0.0f; ///< a powerup's
    Vec3 position{0.0f, 0.0f, 0.0f};
    s32 opener = -1; ///< the player who let it out of what held it, if any
};

/** What the game makes of a touched item: nothing to leave it lying, else how much of its
 * amount is left there (none takes it away). */
using PickupJudge = std::function<std::optional<s32>(const Pickup&)>;

/** A staged judge can refuse the enclosing transaction, separately from leaving
 * an offered item lying. Earlier offers may already have changed their owners. */
struct PickupDecision {
    bool accepted = true;
    std::optional<s32> left;
};
using StagedPickupJudge = std::function<PickupDecision(const Pickup&)>;

/**
 * The pickups a level places, as far as the tower needs them: each powerup's figure, found
 * by name in the archives it is given (the level's own before the powerups'), stood at its
 * instance a tenth of a unit above the floor the collision finds under it, and shown while
 * the party is large enough (an instance's minimum, or exactly that when it is marked so).
 * Each figure plays its first sequence over and over (the crystals turn). A collector
 * touching one takes it: it goes, and a crystal's gem burst plays where it was, its tree's
 * sequence carrying the emitters. The crystals can start unseen and be revealed the way
 * Sumner's welcome does it: from the world's origin outward, each fading in as the reveal
 * reaches it.
 */
class PlacedItems {
public:
    static constexpr f32 kFloorLift = 0.1f;
    static constexpr f32 kThrownFloorLift = 1.0f; ///< ProcessSpewItems rests coins above the floor
    static constexpr f32 kFloorReachAbove = 4.0f; ///< FloorPos starts four units above the instance
    static constexpr f32 kFloorReachBelow = 10.0f; ///< and searches ten units beneath it
    static constexpr s32 kExactPlayersMark = 10;   ///< a minimum past this means exactly
    static constexpr f32 kFrameRate = 30.0f;
    static constexpr f32 kRevealSpread = 15.0f;        ///< units a second the reveal moves out
    static constexpr f32 kRevealLead = 1.75f;          ///< seconds' worth it starts out at
    static constexpr f32 kRevealStep = 8.0f / 255.0f;  ///< alpha gained a frame once reached
    static constexpr f32 kBurstFallbackSeconds = 1.0f; ///< a burst whose tree has no sequence
    /** The realm each crystal value counts towards, the way the original tables it. */
    static constexpr std::array<s32, 14> kCrystalRealms{4, 2,  6, 5, 1, 7,  8,
                                                        3, 10, 5, 2, 5, 10, 15};
    /** The gem burst played for each realm's crystal, by realm. */
    static constexpr std::array<std::string_view, 9> kGemEffects{
        "",           "GETGEMORANGE", "GETGEMRED",    "GETGEMPURPLE",
        "GETGEMBLUE", "GETGEMGREEN",  "GETGEMYELLOW", "GETGEMWHITE",
        "GETGEMBLACK"};
    /** The bursts played for a runestone and a gargoyle piece taken. */
    static constexpr std::string_view kRuneEffect = "GETRUNE";
    static constexpr std::string_view kGargoyleEffect = "GETGARG";

    /** One placed pickup and its figure. */
    struct Item {
        struct Floor {
            s32 object = -1;
            Mat4 local{1.0f}; ///< pickup placement in the supporting object's space
            bool operator==(const Floor&) const = default;
            template <class Digest>
            friend void visitNativeState(Digest& digest, const Floor& value) {
                digest.template fields<2>(value);
            }
        };
        std::optional<Floor> floor;
        std::string name;
        s32 instance = -1; ///< which of the layout's instances it is
        s32 info = -1;
        s32 subtype = 0;
        s32 value = 0;  ///< its amount; a part taken leaves the rest
        s32 health = 0; ///< destructible potion's remaining authored hit points
        u32 flags = 0;
        f32 strength = 0.0f;
        s32 minPlayers = 0;
        f32 radius = 0.0f; ///< how far out it can be touched
        f32 height = 0.0f;
        Vec3 position{0.0f, 0.0f, 0.0f};
        Mat4 transform{1.0f};
        // Stage-retained drawing cache; native state copies only this resource handle.
        std::shared_ptr<TreeModel> model;
        mutable TreeParticles particles; ///< authored emitters, separate from pickup bursts
        TreePose pose;
        const TreeInfo* figure = nullptr; ///< the tree the model and pose come from
        ItemArchive* archive = nullptr;   ///< where the figure and its textures came from
        AnimationPlayer player;           ///< its first sequence, on a loop
        f32 alpha = 1.0f;                 ///< under one while it fades in
        bool visible = false;
        bool taken = false;
        bool contained = false;          ///< opening chest owns it; not yet collectible
        Vec3 velocity{0.0f, 0.0f, 0.0f}; ///< while thrown
        bool thrown = false;             ///< in the air or rolling, not yet at rest
        bool carried = false;            ///< held by one of the great ones, unseen
        s32 opener = -1;                 ///< the player who let it out of a chest or barrel
        f32 noGrabSeconds = 0.0f;        ///< over nought, no one can take it yet
        Mat4 previousTransform{1.0f};
        f32 previousFrame = 0.0f;
        f32 previousAlpha = 1.0f;
        u64 previousGeneration = 0;
        bool presentationCaptured = false;
        u32 continuity = 1; ///< changes on visual cuts; scoped to this level's item lifetime
        /** Native values and same-bound artwork identities, never mutable draw caches. */
        bool operator==(const Item&) const = default;
        friend void visitNativeState(NativeStateDigest& digest, const Item& value);

        /** Whether a party of `players` sees it. */
        bool shownTo(s32 players) const;
        /** Whether a collector is on it. */
        bool touchedBy(const Collector& collector) const;
        /** Whether it may be taken now. */
        bool takeable() const { return visible && !taken && !contained && noGrabSeconds <= 0.0f; }
        /** The realm a crystal counts towards, or -1 for anything else. */
        s32 realm() const;
    };

    /** A burst playing where an item was taken: its tree's sequence, the pose it drives, and
     * the field emitters riding the tree's particle nodes. */
    struct Effect {
        const TreeInfo* figure = nullptr;
        Vec3 position{0.0f, 0.0f, 0.0f};
        AnimationPlayer player;
        TreePose pose;
        std::vector<std::pair<usize, usize>> emitters; ///< tree node, field emitter
        f32 secondsLeft = 0.0f; ///< the time left when the tree has no sequence
        bool emitting = true;
        bool operator==(const Effect&) const = default;
        friend void visitNativeState(NativeStateDigest& digest, const Effect& value);
    };

private:
    struct Simulation {
        std::vector<Item> items;
        std::vector<Effect> effects;
        ParticleField bursts;
        s32 players = 0;
        f32 revealTime = 0;
        bool revealing = false;
        bool capturePending = false;
        bool burstsAdvanced = false;
        bool operator==(const Simulation&) const = default;
        template <class Digest>
        friend void visitNativeState(Digest& digest, const Simulation& value) {
            digest.template fields<8>(value);
        }
    };

public:
    class LocalSnapshot {
        friend class PlacedItems;
        Simulation m_state;
        std::vector<TextureAnimator::Clock> m_clocks;
        const PlacedItems* m_owner = nullptr;
        const WorldCollision* m_collision = nullptr;
        std::weak_ptr<const u8> m_binding;
    };
    PlacedItems() = default;
    PlacedItems(const PlacedItems&) = delete;
    PlacedItems& operator=(const PlacedItems&) = delete;
    PlacedItems(PlacedItems&&) = default;
    PlacedItems& operator=(PlacedItems&&) = default;
    ~PlacedItems() = default;
    void saveLocal(LocalSnapshot& saved) const;
    bool canRestoreLocal(const LocalSnapshot& saved) const;
    bool equalLocal(const LocalSnapshot& left, const LocalSnapshot& right) const;
    bool restoreLocal(const LocalSnapshot& saved);
    bool appendNativeDigest(NativeStateDigest& digest) const;
    bool appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& saved) const;
    bool registerNativeResources(NativeStateResources& resources) const;

    /** Stands every powerup instance of the layout whose figure an archive holds, then the
     * specials the original's code adds to the level named `level` (codePlacedSpecials);
     * false when none could be placed. The collision, when given, sets their height. */
    bool bind(RenderDevice& device, const WorldLayout& layout, const WorldCollision* collision,
              std::span<ItemArchive* const> archives, std::string_view level = {});
    void clear();
    usize size() const { return m_sim.items.size(); }
    const Item& item(usize index) const { return m_sim.items[index]; }
    /** Last derived draw pose, if rendered. Not native continuation state. */
    const TreePose* presentationPoseOf(usize index) const {
        return index < m_presentedPoses.size() ? &m_presentedPoses[index] : nullptr;
    }
    /** Trusted presentation resources; archive order is part of the level's asset identity. */
    std::span<ItemArchive* const> archives() const { return m_archives; }
    f32 textureFrame(const Item& item) const;
    /** Read-only native bank; copy it before retaining a render-only picture. */
    const TextureAnimator* textureAnimator(const ItemArchive* archive) const;
    bool particlesAdvanced() const { return m_sim.burstsAdvanced; }
    /** Follow a container's animated socket without floor snapping. */
    void attach(usize index, const Mat4& transform, bool contained);
    /** Item number `index` is gone, as what lay in a chest blown apart is. */
    void discard(usize index);
    /** The bottles lying where a thrown weapon can break them (fn_8005EE18: out of any chest,
     * at rest, and breakable). */
    std::vector<usize> shootablePotions() const;
    /** A thrown weapon's `damage` on potion number `index`; its kind when that broke it. */
    std::optional<s32> strikePotion(usize index, f32 damage);
    static constexpr u32 kPotionKind = 0xF; ///< of a potion's flags: its colour
    usize visibleCount() const;
    s32 playerCount() const { return m_sim.players; }

    /** Shows the items a party of `players` sees. */
    void setPlayerCount(s32 players);
    /** Removes the tower's introductory crystal pickups once the province gate is earned. */
    void retireCrystals();
    /** Poison exposed food within a gas cloud, retaining the pickup's placement and
     * identity. Returns newly changed items, for the retail gas-spoils-food message. */
    usize poisonFood(RenderDevice& device, const Vec3& position, f32 radius, f32 damage);
    /** What a class family's potion magic did to an item, and how the item stands. */
    struct PerkChange {
        MagicPerkDeed deed = MagicPerkDeed::JunkToSilver;
        Mat4 transform{1.0f};
        bool shows = true; ///< whether its LEVELUP tree plays
    };
    /** A caster's potion magic over the exposed items within `radius` (fn_8005BA1C): the
     * treasure family's makes junk (worth ten or less) silver worth 100, or from level 50
     * gold worth 200; the food family's makes spoiled fruit an apple worth 50 and, from 50,
     * spoiled meat a chicken worth 100. Changed items no longer qualify. */
    std::vector<PerkChange> bless(RenderDevice& device, const Vec3& position, f32 radius,
                                  MagicPerk perk);
    struct BlastChange {
        Vec3 position{0};
        bool destroyed = false;    ///< otherwise treasure was reduced to junk
        std::optional<s32> potion; ///< shattered bottle; zero selects the next magic color
        Mat4 transform{1};         ///< the destroyed item's placement, including orientation
    };
    /** Explosions destroy exposed food/powerups and reduce treasure to junk.
     * Quest pickups are protected; shattered potions request an ownerless magic wave. */
    std::vector<BlastChange> blast(RenderDevice& device, const Vec3& position, f32 radius,
                                   f32 damage, bool destroysPickups = true);
    /** The offer made to the first touching collector for this item. Refusing
     * that offer never retries another collector in the same collection step. */
    std::optional<Pickup> pickupFor(usize index, std::span<const Collector> collectors) const;
    /** Takes whatever the collectors touch and starts its burst; the pickups are returned
     * for the game to hand out. With a `judge`, each touched item is its to take, take part
     * of or leave; only those it took from are returned. */
    std::vector<Pickup> collect(RenderDevice& device, std::span<const Collector> collectors,
                                const PickupJudge& judge = {});
    /** Drops a pickup of the level's item record named `name` at `position` (where AddItemSub
     * sets it, with a collision), as a chest or a fallen enemy leaves one, not to be taken for
     * `noGrabSeconds`; false when the level has no such record or no archive its figure. */
    bool place(RenderDevice& device, std::string_view name, const Vec3& position,
               const WorldCollision* collision, f32 noGrabSeconds = 0);
    /** Drops the item of record number `record`, holding `amount` when that is over none
     * (a chest's keys) rather than the record's own. */
    bool placeRecord(RenderDevice& device, s32 record, const Vec3& position,
                     const WorldCollision* collision, s32 amount = 0);
    /** Throws a pickup of the record named `name` at `velocity` from where AddItemSub sets it
     * under `position` (StartSpewItem places each by PlaceItem, 0x8001B210, before it flies):
     * it sails out, falls, bounces and rolls to a stop on the floor the collision finds (or is
     * lost, falling where there is none), and cannot be taken for `noGrabSeconds`. It holds
     * `amount` when that is over none (BossSpewCoins writes a coin's worth over its record's,
     * which the level's table keeps at a tenth). False as for `place`. */
    bool throwItem(RenderDevice& device, std::string_view name, const Vec3& position,
                   const Vec3& velocity, const WorldCollision* collision, f32 noGrabSeconds,
                   std::optional<f32> strength = std::nullopt, s32 amount = 0);
    /** The pickup nearest `position` within `reach` along the ground and `rise` up or down
     * that nothing yet holds, now held and unseen (fn_8005D0C4: a great one's to carry). */
    std::optional<usize> claim(const Vec3& position, f32 reach, f32 rise);
    /** Who let item `index` out of the chest or barrel that held it (the item's opener). */
    void setOpener(usize index, s32 player) {
        if (index < m_sim.items.size()) {
            m_sim.items[index].opener = player;
        }
    }
    /** Lets a held pickup go from `position` at `velocity`, as `throwItem` throws one. */
    bool release(usize index, const Vec3& position, const Vec3& velocity,
                 const WorldCollision* collision, f32 noGrabSeconds);
    /** Sets a held pickup down at rest where AddItemSub puts it from `position`, as a bag's
     * effect leaves what it carried where it ends (ProcessEffects, 0x80096F54). */
    bool setDown(usize index, const Vec3& position, const WorldCollision* collision,
                 f32 noGrabSeconds);
    /** Whether any gold lies untaken. */
    bool goldLeft() const;
    /** Capture before the supporting floors or container sockets move this simulation step. */
    void capturePresentation();
    /** Instant platform relocations must also cut their riders, even over short distances. */
    void snapPresentation();
    /** Turns the figures, flies what was thrown and plays the bursts on by `seconds`. */
    void update(f32 seconds);
    /** Carries resting pickups with their supporting world objects, without advancing time. */
    void syncFloors();
    // How a thrown item flies, as the original's coins do.
    static constexpr f32 kGravity = 32.0f; ///< units a second each second
    static constexpr f32 kBounce = 0.4f;   ///< of the fall's speed, back up
    static constexpr f32 kRestHeight =
        0.1f; ///< this near the floor it touches down; a bounce that would not clear it is the last
    static constexpr f32 kAirDrag = 0.5f;    ///< of its speed sideways lost a second aloft
    static constexpr f32 kGroundDrag = 4.0f; ///< and touching down
    static constexpr f32 kThrownFloorReach =
        100.0f; ///< how far under a flying item the floor is looked for
    usize effectCount() const { return m_sim.effects.size(); }
    const Effect& effect(usize index) const { return m_sim.effects[index]; }
    const ParticleField& bursts() const { return m_sim.bursts; }
    /** Hides the crystals for reveal() to bring in. */
    void hideCrystals();
    /** Moves the reveal `seconds` on: crystals within its reach fade in. */
    void reveal(f32 seconds);
    bool revealing() const { return m_sim.revealing; }
    /** Particles alive over every burst. */
    usize burstParticleCount() const { return m_sim.bursts.particleCount(); }
    void draw(RenderDevice& device, const Mat4& clip, const WorldLighting& lighting,
              const CameraFrame* camera = nullptr, TreeModel::Pass pass = TreeModel::Pass::All,
              f32 frameBlend = -1.0f) const;
    /** Where each shown item stands as drawn at `frameBlend`, with its index, so a pass of
     * its parts can take its place among the scenery's sorted objects. */
    void shownPlaces(std::vector<Vec3>& places, std::vector<usize>& items,
                     f32 frameBlend = -1.0f) const;
    /** Draws one item's `pass`, with its own particles when the pass composites effects. */
    void drawItem(usize index, RenderDevice& device, const Mat4& clip,
                  const WorldLighting& lighting, const CameraFrame* camera, TreeModel::Pass pass,
                  f32 frameBlend = -1.0f) const;
    /** Draws the bursts of the items taken, which follow the items' blended parts. */
    void drawBursts(RenderDevice& device, const Mat4& clip, const CameraFrame* camera,
                    f32 frameBlend = -1.0f) const;
    /** Marks `id` out with `highlight` as it is drawn, as the developer console's
     * selection; null, or nobody's id, marks nothing. */
    void setHighlight(s32 id, const SelectionHighlight* highlight) {
        m_highlightedId = id;
        m_highlight = highlight;
    }

private:
    /** Whether an item is drawn between its last two placements at `frameBlend`. */
    static bool presentationBlends(const Item& item, f32 frameBlend);
    Mat4 presentedTransform(usize index, f32 frameBlend) const;
    bool appendDigest(NativeStateDigest& digest, const LocalSnapshot* saved) const;
    std::optional<std::vector<Pickup>>
    collectUsing(std::span<const Collector> collectors, const StagedPickupJudge& judge,
                 const std::function<bool(std::string_view, const Vec3&)>& burst);
    void startEffect(RenderDevice& device, std::string_view tree, const Vec3& position);
    static std::optional<s32> damagePotion(Item& item, const ItemInfo& info, f32 damage);

    Simulation m_sim;
    // Interpolated draw poses are scratch, not part of a pickup's native state.
    // Each is evaluated again before use, including after a corrected item birth.
    mutable std::vector<TreePose> m_presentedPoses;
    struct FigureBinding {
        const TreeInfo* tree = nullptr;
        ItemArchive* archive = nullptr;
        const RenderDevice* device = nullptr;
        std::shared_ptr<TreeModel> model;
        TreeParticles birthParticles;
        TreePose::Cycle cycle; ///< the frames its first sequence shows on a loop
    };
    std::vector<FigureBinding> m_figures;
    /** An archive's texture animations, shown on every item that came from it. */
    struct ArchiveMotion {
        ItemArchive* archive = nullptr;
        TextureAnimator animator;
    };

    void applyTextureMotion();

    std::vector<ItemArchive*> m_archives;
    AssetScope m_scope;            ///< the same archives, searched in order for figures and bursts
    std::vector<ItemInfo> m_infos; ///< the level's item records, for dropping more
    /** Builds the figure of an item named `name`; false when no archive holds it. */
    bool makeFigure(RenderDevice& device, Item& item);
    std::optional<s32> recordOf(std::string_view name) const;
    /** The record of a code-placed special's kind, added the first time one stands. */
    s32 specialRecord(const CodePlacedSpecial& special);
    static void setRecord(Item& item, const ItemInfo& info, s32 record, s32 amount);
    static void placeAt(Item& item, const Vec3& position, const WorldCollision* collision);
    static void throwFrom(Item& item, const Vec3& position, const Vec3& velocity,
                          const WorldCollision* collision, f32 noGrabSeconds,
                          std::optional<f32> strength);
    static void releaseFrom(Item& item, const Vec3& position, const Vec3& velocity,
                            const WorldCollision* collision, f32 noGrabSeconds, s32 players);
    bool replaceFigure(RenderDevice& device, Item& item, std::string_view name);
    bool exposedWithin(const Item& item, const Vec3& position, f32 radius) const;
    s32 m_highlightedId = -1;                        ///< the developer console's selection
    const SelectionHighlight* m_highlight = nullptr; ///< how it is marked out, while drawn
    /** Flies a thrown item `seconds` on. */
    void fly(Item& item, f32 seconds);
    static void restOnFloor(Item& item, const WorldCollision* collision, f32 lift);
    /** AddItemSub for an item the level sets: at its rest height (itemRestAt), riding the
     * moving floor it rests on; without a world it keeps its height. */
    static void setOnFloor(Item& item, const WorldCollision* collision);
    std::vector<ArchiveMotion> m_motions;
    const WorldLayout* m_layout = nullptr;
    std::shared_ptr<const u8> m_checkpointBinding = std::make_shared<const u8>(0);
    const WorldCollision* m_collision = nullptr; ///< the floor thrown items land on
};

} // namespace gdl::game
