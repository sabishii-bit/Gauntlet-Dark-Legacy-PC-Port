#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <optional>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/math/ApproximateLength.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "TestSupport.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/MissileTarget.h"
#include "game/combat/PowerupFlags.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/party/PlayerRuntime.h"
#include "game/players/Knockback.h"
#include "game/players/MeleeSelection.h"
#include "game/players/PlayerAnimator.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** How far apart two points stand along the ground. */
f32 across(const Vec3& a, const Vec3& b) {
    return glm::length(Vec2{a.x - b.x, a.z - b.z});
}

/** How far apart two points stand along the ground as the original's contacts measure it
 * (fqdist, combat.c 549-555): a little further than `across` off the axes. */
f32 fastAcross(const Vec3& a, const Vec3& b) {
    return approximateFlatLength(a - b);
}

/** The room's Auto Melee and the hero's own Auto Attack control. */
struct Controls {
    bool autoMelee = false;
    bool autoAttack = true;
};

/** An invulnerable warrior on open ground in the Fields, facing east, with the level's own
 * generators and swarm gone and one foe `foeDistance` off to its north-east, facing `foeFacing`:
 * an asleep grunt, or, when `kind` is Death's, an awake Death. */
struct FieldsFoe {
    static constexpr s32 kPlayer = 3;
    static constexpr f32 kToFoe = kPi * 0.25f; ///< the heading from the start to the foe

    GameConfig config;
    test::FakeRenderDevice device;
    LevelCatalog levels;
    LevelWorld world;
    GameServices context;
    PlayScene scene;
    f64 step = 0;
    Vec3 start{0};
    s32 foe = -1;

    FieldsFoe(const std::filesystem::path& root, s32 fps, Controls controls, const Vec3& foeFacing,
              f32 turbo = 0, s32 kind = kGruntKind, f32 foeDistance = 6) {
        config.combat.autoMelee = controls.autoMelee;
        REQUIRE(levels.load(root));
        REQUIRE(world.load(device, root, *levels.byName("G1")));
        context.config = &config;
        context.levels = &levels;
        context.unpackedRoot = root;
        CharacterSave save;
        save.autoAttack = controls.autoAttack;
        save.progress().inventory.addPowerup(powerup::kArmor, armor::kInvulnerable, 0, -1);
        PartyMember member{kPlayer, save};
        member.turbo = turbo;
        const std::array party{member};
        PlayOptions options;
        options.welcome = false;
        options.position = Vec3{18.8f, 0.2f, 0.7f};
        options.yaw = kPi * 0.5f;
        REQUIRE(scene.open(device, context, world, party, options));
        const auto entering = [&] {
            return scene.spawning() || scene.animator(kPlayer)->entering();
        };
        step = 1.0 / fps;
        for (s32 frame = 0; frame < fps * 7 && entering(); ++frame) {
            scene.update(step, {});
        }
        REQUIRE_FALSE(entering());
        start = actor().position();
        const auto& enemies = scene.enemies();
        REQUIRE(enemies.within(start, 12).empty());
        REQUIRE(scene.generators().within(start, 8).empty());
        // The level's own generators and swarm go, so that none of them comes to steer the hero.
        for (s32 id = 0; std::cmp_less(id, scene.generators().count()); ++id) {
            if (scene.generators().standing(id)) {
                test::OpponentsSeam(scene).strikeGenerator(id, 1.0e9f, -1);
            }
        }
        for (s32 id = 0; id < Enemies::kMost; ++id) {
            if (enemies.alive(id)) {
                EnemyHit hit;
                hit.damage = 1.0e9f;
                test::OpponentsSeam(scene).hurtEnemy(id, hit);
            }
        }
        REQUIRE(test::OpponentsSeam(scene).loadKind(kind));
        EnemySpawn spawn;
        spawn.kind = kind;
        spawn.placed = true;
        spawn.asleep = kind != kDeathKind;
        spawn.position = start + foeDistance * toFoe();
        spawn.direction = foeFacing;
        const auto id = test::OpponentsSeam(scene).spawnEnemy(spawn, {});
        REQUIRE(id);
        foe = *id;
    }
    FieldsFoe(const FieldsFoe&) = delete;
    FieldsFoe& operator=(const FieldsFoe&) = delete;
    FieldsFoe(FieldsFoe&&) = delete;
    FieldsFoe& operator=(FieldsFoe&&) = delete;
    ~FieldsFoe() { scene.close(); }

    static Vec3 toFoe() { return {std::sin(kToFoe), 0, std::cos(kToFoe)}; }
    const PlayerActor& actor() const { return *scene.actor(kPlayer); }
    Vec3 foeAt() const { return scene.enemies().positionOf(foe); }
    /** The original meets the collision centre col_radius, the whole width, off the body. */
    f32 held() const { return actor().reach() + scene.enemies().radiusOf(foe); }
    /** The foe as a swing takes aim at it. */
    MissileTarget aimedAt() const {
        const auto targets = scene.enemies().targets();
        const auto target = std::ranges::find(targets, foe, &MissileTarget::id);
        REQUIRE(target != targets.end());
        REQUIRE(target->acquisition);
        return *target;
    }

    /** One update with the stick pushed toward `heading`, strafing or charging as asked. */
    void move(f32 heading, bool strafe, bool charge = false) {
        PlayScene::Inputs input{};
        const f32 stick = heading - scene.viewCamera().yaw;
        input[kPlayer].move = MoveInput{Vec2{std::sin(stick), std::cos(stick)}, 1};
        input[kPlayer].strafe = strafe;
        input[kPlayer].chargePressed = charge;
        REQUIRE(scene.update(step, input) == PlayOutcome::Running);
        // Nothing else of the swarm comes near enough to steer the hero.
        const auto close = scene.enemies().within(actor().position(), 8);
        REQUIRE(std::ranges::all_of(close, [&](s32 id) { return id == foe; }));
    }
};

TEST_CASE("a strafing hero is held where it runs into an enemy, by Auto Melee's stop while the "
          "hero's own Auto Attack is on and otherwise by the original's trim",
          "[game][screens][assets][auto-attack-stop][auto-attack-off]") {
    // With Auto Attack on, PlayerMotion zeroes a step that would end within col_radius of the body
    // of one of the swarm (0x80082820-0x8008283C). A strafe never forces Auto Attack's swing
    // (motions 9 to 12), so only the stop holds the hero. Without the room's Auto Melee, or with
    // the hero's own control off, the step is trimmed toward the point the grunt puts it out to,
    // 2.5 off its middle, inside that reach (pmotion.c 4195-4232, 3262-3302): the strafe heads on
    // toward that point along both ground axes, so it is held where it began all the same, and
    // the push it leaves is spent on the steps held after it. The reach is measured as the
    // original's contact test measures it, by fqdist.
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    const s32 fps = GENERATE(30, 60);
    const auto controls =
        GENERATE(Controls{false, true}, Controls{true, true}, Controls{true, false});
    const bool stops = controls.autoMelee && controls.autoAttack;
    CAPTURE(fps, controls.autoMelee, controls.autoAttack);
    // One way to strafe, a ninth of a half turn (twenty degrees) past the line to the grunt: the
    // hero would pass 2.05 from its middle.
    constexpr f32 kStrafe = FieldsFoe::kToFoe + kPi / 9.0f;
    const Vec3 way{std::sin(kStrafe), 0, std::cos(kStrafe)};
    FieldsFoe fields{root, fps, controls, -way};
    const PlayerActor& actor = fields.actor();
    const Vec3 start = actor.position();
    for (s32 along = 0; along <= 10; ++along) {
        const Vec3 point = start + static_cast<f32>(along) * way;
        REQUIRE(fields.world.collision().floorAt(point, 0.25f, 0.25f));
        for (usize i = 0; i < fields.scene.fixtures().barrels().size(); ++i) {
            if (fields.scene.fixtures().barrels().standing(i)) {
                const auto& barrel = fields.scene.fixtures().barrels().barrel(i);
                REQUIRE(across(barrel.figure.position(), point) - barrel.radius >
                        actor.reach() + 2.0f);
            }
        }
    }
    const Vec3 at = fields.foeAt();
    const f32 held = fields.held();
    REQUIRE(across(start, at) > held + 2);
    f32 stride = 0;
    f32 nearest = fastAcross(start, at);
    std::optional<Vec3> rest;
    for (s32 frame = 0; frame < fps * 3 && !rest; ++frame) {
        const Vec3 before = actor.position();
        fields.move(kStrafe, true);
        const f32 moved = across(actor.position(), before);
        const f32 gap = fastAcross(actor.position(), at);
        nearest = std::min(nearest, gap);
        if (gap > held + 1) {
            stride = std::max(stride, moved);
        }
        if (stride > 0 && moved < 1e-4f) {
            rest = actor.position();
        }
    }
    REQUIRE(stride > 0);
    CAPTURE(stride, nearest, held, stops);
    REQUIRE(rest);
    CAPTURE(fastAcross(*rest, at));
    CHECK(fastAcross(*rest, at) >= held - 1e-4f);
    CHECK(fastAcross(*rest, at) <= held + stride + 1e-4f);
    for (s32 frame = 0; frame < 90; ++frame) {
        fields.move(kStrafe, true);
        nearest = std::min(nearest, fastAcross(actor.position(), at));
        CHECK(across(actor.position(), *rest) < 1e-4f);
    }
    CHECK(nearest >= held - 1e-4f);
    // Walking straight away frees the hero either way.
    const Vec3 freed = actor.position();
    const Vec3 away = freed - at;
    for (s32 frame = 0; frame < fps / 2; ++frame) {
        fields.move(std::atan2(away.x, away.z), false);
    }
    CHECK(across(actor.position(), freed) > 1);
    CHECK(across(actor.position(), at) > across(freed, at) + 1);
}

TEST_CASE("without Auto Melee a hero standing still within an enemy's reach is not pushed off "
          "it",
          "[game][screens][assets][auto-attack-off]") {
    // A body standing still on a floor that has not moved answers PlayerCollideFloor's 0, which
    // counts as a wall met (pmotion.c 4391-4398, 1240-1242), so a creature it meets zeroes its
    // step with nothing left to push (1412-1414) instead of trimming it toward the point the
    // creature puts it out to (4195-4232). A grunt asleep within the hero's whole width, short of
    // that point, leaves the hero standing where it is with no push velocity: the trim would
    // leave it one toward the point every update, which each step it carried would spend again.
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    const s32 fps = GENERATE(30, 60);
    CAPTURE(fps);
    constexpr f32 kApart = 2.75f;
    FieldsFoe fields{root, fps, Controls{false, true}, -FieldsFoe::toFoe(), 0, kGruntKind, kApart};
    const PlayerActor& actor = fields.actor();
    const Vec3 start = actor.position();
    const f32 apart = across(start, fields.foeAt());
    REQUIRE(apart < fields.held());
    REQUIRE(apart > actor.reach() + std::trunc(fields.scene.enemies().radiusOf(fields.foe)));
    const PlayerRuntime& hero = *fields.scene.runtime(FieldsFoe::kPlayer);
    for (s32 frame = 0; frame < fps; ++frame) {
        REQUIRE(fields.scene.update(fields.step, {}) == PlayOutcome::Running);
        CAPTURE(frame);
        CHECK(across(actor.position(), start) < 1e-4f);
        // What the push velocity would carry the body over a native frame.
        Knockback carried = hero.knockback;
        CHECK(carried.step(1.0f / Knockback::kFrameRate, actor.speed()) == Vec3{0});
    }
}

TEST_CASE("under Auto Melee a hero's charge at an enemy runs on where a step stops dead",
          "[game][screens][assets][auto-attack-stop][charge]") {
    // Auto Attack zeroes a step into one of the swarm, but a charge into one runs on at three
    // quarters of its pace (0x80082724-0x80082760), so it comes inside the whole width a step is
    // held off by and rams the grunt.
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    const s32 fps = GENERATE(30, 60);
    CAPTURE(fps);
    FieldsFoe fields{root, fps, Controls{true, true}, -FieldsFoe::toFoe(), 50.0f};
    const f32 health = fields.scene.enemies().healthOf(fields.foe);
    fields.move(FieldsFoe::kToFoe, false, true);
    REQUIRE(fields.scene.animator(FieldsFoe::kPlayer)->shoving());
    // Measured against where the grunt stood as each step was taken: a ram throws it back.
    f32 nearest = across(fields.actor().position(), fields.foeAt());
    for (s32 frame = 0; frame < fps * 2 && fields.scene.animator(FieldsFoe::kPlayer)->shoving();
         ++frame) {
        const Vec3 at = fields.foeAt();
        fields.move(FieldsFoe::kToFoe, false);
        nearest = std::min(nearest, across(fields.actor().position(), at));
    }
    CAPTURE(nearest, fields.held());
    CHECK(nearest < fields.held() - 0.25f);
    CHECK(fields.scene.enemies().healthOf(fields.foe) < health);
}

TEST_CASE("under Auto Melee a hero walking at an enemy swings in the update whose step brings it "
          "within a swing",
          "[game][screens][assets][auto-melee]") {
    // PlayerMotion forces Auto Attack's swing after the frame's step, measuring from the
    // collision centre where the step ends to the target's collision point, less its radius
    // (PlayerGetTarget at 0x80082B88, then the forced swing at 0x80083040-0x800830D0), against
    // a swing's reach past the whole width (lbl_80347BD0).
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    const s32 fps = GENERATE(30, 60);
    CAPTURE(fps);
    FieldsFoe fields{root, fps, Controls{true, true}, -FieldsFoe::toFoe()};
    const PlayerActor& actor = fields.actor();
    const PlayerAnimator& animator = *fields.scene.animator(FieldsFoe::kPlayer);
    const f32 swing = actor.reach() + MeleeSelection::kSwingReach;
    const auto gapTo = [&](const MissileTarget& target) {
        return glm::distance(target.acquisition->point, actor.followPoint()) - target.radius;
    };
    REQUIRE(gapTo(fields.aimedAt()) > swing + 1);
    REQUIRE_FALSE(animator.meleeing());
    std::optional<s32> within;
    std::optional<s32> swung;
    for (s32 frame = 0; frame < fps * 3 && !swung; ++frame) {
        // Measured against where the grunt stood as the step was taken.
        const MissileTarget target = fields.aimedAt();
        fields.move(FieldsFoe::kToFoe, false);
        if (!within && gapTo(target) < swing) {
            within = frame;
        }
        if (animator.meleeing()) {
            swung = frame;
        }
    }
    REQUIRE(within);
    REQUIRE(swung);
    CHECK(*swung == *within);
}

TEST_CASE("a hero without the Anti-Death halo walking at Death is held off him as by the rest of "
          "the swarm, and under Auto Melee swings at him",
          "[game][screens][assets][death][auto-attack-stop][auto-melee]") {
    // PlayerCollideItems passes only IT of the swarm, so Death is met at col_radius and his
    // radius (pmotion.c 4126-4145): with Auto Attack the step stops dead there
    // (0x80082820-0x8008283C), and otherwise it is trimmed toward the point he puts it out to,
    // 2.5 off his middle, inside that reach, which holds a walk at him where it began all the
    // same (pmotion.c 4195-4232).
    // What the stopped step met seeds the forced swing, which asks nothing of his type
    // (0x80083078-0x800830C4).
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/DEATH/ANIM.PS2");
    const s32 fps = GENERATE(30, 60);
    const auto controls = GENERATE(Controls{false, true}, Controls{true, true});
    const bool stops = controls.autoMelee && controls.autoAttack;
    CAPTURE(fps, controls.autoMelee);
    FieldsFoe fields{root, fps, controls, -FieldsFoe::toFoe(), 0, kDeathKind};
    const PlayerActor& actor = fields.actor();
    const f32 held = fields.held();
    REQUIRE(across(actor.position(), fields.foeAt()) > held + 2);
    f32 nearest = across(actor.position(), fields.foeAt());
    f32 stride = 0;
    std::optional<Vec3> rest;
    bool drained = false;
    bool swung = false;
    for (s32 frame = 0; frame < fps * 3; ++frame) {
        // Measured against where he stood as the step was taken; he comes on to drain the hero.
        const Vec3 at = fields.foeAt();
        const Vec3 before = actor.position();
        const Vec3 toward = at - before;
        fields.move(std::atan2(toward.x, toward.z), false);
        const f32 moved = across(actor.position(), before);
        const f32 gap = across(actor.position(), at);
        nearest = std::min(nearest, gap);
        if (gap > held + 1) {
            stride = std::max(stride, moved);
        }
        if (!rest && stride > 0 && moved < 1e-4f) {
            rest = actor.position();
        }
        drained = drained || fields.scene.enemies().draining(fields.foe);
        swung = swung || fields.scene.animator(FieldsFoe::kPlayer)->meleeing();
    }
    REQUIRE(stride > 0);
    CAPTURE(nearest, stride, held);
    // Held off, he still comes to his own touch and drains.
    CHECK(drained);
    CHECK(swung == stops);
    REQUIRE(rest);
    CHECK(nearest >= held - 1e-4f);
    CHECK(nearest <= held + stride + 1e-4f);
}
} // namespace
