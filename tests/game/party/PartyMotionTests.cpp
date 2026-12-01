#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/AnimationSet.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/ApproximateLength.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/enemies/DeathTestSupport.h"
#include "game/enemies/LevelOpponents.h"
#include "game/enemies/ScriptedOpponents.h"
#include "game/hud/PowerupSelector.h"
#include "game/party/FloorRiding.h"
#include "game/party/PartyCollision.h"
#include "game/party/PartyCombo.h"
#include "game/party/PartyMotion.h"
#include "game/party/PlayerAttacksFixture.h"
#include "game/party/PlayerHealth.h"
#include "game/party/ScriptedMotion.h"
#include "game/players/ComboMove.h"
#include "game/players/CursorAim.h"
#include "game/players/ExitWait.h"
#include "game/players/Knockback.h"
#include "game/players/PlayerActor.h"
#include "game/players/PlayerAnimator.h"
#include "game/rollback/SessionInputs.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

struct Fixture {
    std::array<PlayerRuntime, 2> players;
    std::array<PlayInput, 4> inputs;
    WorldCollision collision;
    std::vector<std::string> calls;
    std::vector<usize> fallen; ///< who the step reported gone
    test::MotionScript events{
        .perform =
            [this](usize i, PartyMotion::Action action) {
                if (action == PartyMotion::Action::Fallen) {
                    fallen.push_back(i);
                    return;
                }
                REQUIRE(action == PartyMotion::Action::NoPotion);
                calls.push_back("help" + std::to_string(i));
            },
        .select =
            [this](usize i, const SelectorInput&, s32 ticks) {
                REQUIRE(ticks == 2);
                calls.push_back("select" + std::to_string(i));
            },
        .advanceTurbo = [](usize, s32, f32) { FAIL("No figure, no animation events"); },
        .thrownImpact = {},
        .aim = {},
        .limitMovement = {},
        .attackDeed = {},
        .automaticMeleeDeed = {},
        .meleeSense = {},
        .deathContact = {},
        .grabDeath = {},
        .itemStep = {},
        .resolveMovement = {},
        .startPoint = {},
        .comboImpact = {},
        .flying = {},
        .bearsLegend = {},
        .restraint = {}};
    test::ScriptedMotion level{events};

    Fixture() {
        CollisionTriangle first;
        first.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, -100}, Vec3{100, 0, 100}};
        first.normal = Vec3{0, 1, 0};
        first.object = 0;
        CollisionTriangle second;
        second.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, 100}, Vec3{-100, 0, 100}};
        second.normal = first.normal;
        second.object = 0;
        collision.build({first, second});
        players[0].actor.spawn(3, {}, nullptr, Vec3{0, 0, 0}, 0);
        players[1].actor.spawn(1, {}, nullptr, Vec3{10, 0, 0}, 0);
    }
    std::vector<CameraSubject> step(bool held = false) {
        return PartyMotion::step(players, inputs, held, 0, 2, 1.0f / 30.0f, collision, level);
    }
};

/** The cues' names, by their place in PartyMotion::Action. */
constexpr std::array<std::string_view, 16> kActionNames{
    "NoPotion",   "Ram",          "ThrowWeapon", "FamiliarShot", "StrongThrow", "SuperShot",
    "ItemAttack", "ShieldPotion", "UsePotion",   "ThrowPotion",  "FirstFoot",   "SecondFoot",
    "Melee",      "Fallen",       "Tagged",      "ComboStart"};
static_assert(kActionNames.size() == static_cast<usize>(PartyMotion::Action::ComboStart) + 1);

/** A script that notes every question and cue of a step in `log`, by name and party index, in
 * the order the step makes them, each answering as a level with nothing in it would. */
test::MotionScript orderLog(std::vector<std::string>& log) {
    const auto note = [&log](std::string_view what, usize i) {
        log.push_back(std::format("{}{}", what, i));
    };
    return {.perform =
                [&log](usize i, PartyMotion::Action action) {
                    log.push_back(
                        std::format("perform{}:{}", i, kActionNames[static_cast<usize>(action)]));
                },
            .select = [note](usize i, const SelectorInput&, s32) { note("select", i); },
            .advanceTurbo = [note](usize i, s32, f32) { note("advanceTurbo", i); },
            .thrownImpact = [note](usize i, f32) { note("thrownImpact", i); },
            .aim = [note](usize i) -> std::optional<Vec3> {
                note("aim", i);
                return std::nullopt;
            },
            .limitMovement =
                [note](usize i, const Vec3&, const Vec3& after) {
                    note("limitMovement", i);
                    return after;
                },
            .attackDeed =
                [note](usize i, bool strong, bool, const Vec3&) {
                    note("attackDeed", i);
                    return strong ? PlayerDeed::StrongAttack : PlayerDeed::Attack;
                },
            .automaticMeleeDeed =
                [note](usize i, const Vec3&) {
                    note("automaticMeleeDeed", i);
                    return PlayerDeed::None;
                },
            .meleeSense =
                [note](usize i, bool, const Vec3&) {
                    note("meleeSense", i);
                    return MeleeSense{};
                },
            .deathContact = [note](usize i, f32) -> std::optional<Vec3> {
                note("deathContact", i);
                return std::nullopt;
            },
            .grabDeath = [note](usize i, s32, bool, f32) -> std::optional<Vec3> {
                note("grabDeath", i);
                return std::nullopt;
            },
            .itemStep =
                [note](usize i, const Vec3&, const Vec3& to) {
                    note("itemStep", i);
                    return to;
                },
            .resolveMovement = [note](usize i, const Vec3&, const Vec3& to, bool) -> CreatureStep {
                note("resolveMovement", i);
                return {to};
            },
            .startPoint = [&log]() -> std::optional<Vec3> {
                log.emplace_back("startPoint");
                return std::nullopt;
            },
            .comboImpact =
                [note](usize i, usize, f32, const Vec3&, const Vec3&) {
                    note("comboImpact", i);
                    return ComboImpact{};
                },
            .flying =
                [note](usize i) {
                    note("flying", i);
                    return false;
                },
            .bearsLegend =
                [note](usize i) {
                    note("bearsLegend", i);
                    return false;
                },
            .restraint =
                [note](usize i) {
                    note("restraint", i);
                    return PartyMotion::Restraint{};
                }};
}

TEST_CASE("a member's attack step is its own, and stays until that member next steps",
          "[party-motion][alpha-contact-target]") {
    Fixture f;
    for (auto& player : f.players) {
        player.attackStep = PlayerRuntime::AttackStep{Vec3{999}, Vec3{999}};
    }
    f.inputs[3].attack = true;
    f.inputs[1].attack = true;
    s32 queries = 0;
    // Before its step, a member's own queries see no step: its last one went as its motion began.
    f.events.attackDeed = [&](usize i, bool, bool, const Vec3&) {
        CHECK_FALSE(f.players[i].attackStep);
        return PlayerDeed::Attack;
    };
    f.events.aim = [&](usize i) -> std::optional<Vec3> {
        ++queries;
        REQUIRE(f.players[i].attackStep);
        CHECK(f.players[i].attackStep->from == f.players[i].actor.followPoint());
        CHECK(f.players[i].attackStep->to == f.players[i].actor.followPoint());
        if (i == 1) {
            // The first member's step stays, and is its own, not the one the second's query
            // reads.
            REQUIRE(f.players[0].attackStep);
            CHECK(f.players[0].attackStep->to == f.players[0].actor.followPoint());
            CHECK(f.players[0].attackStep->to != f.players[1].attackStep->to);
        }
        return std::nullopt;
    };
    f.step();
    CHECK(queries == 2);
    // After the step, each member that stepped holds its own, for what the frame does next.
    for (const auto& player : f.players) {
        REQUIRE(player.attackStep);
        CHECK(player.attackStep->from == player.actor.followPoint());
        CHECK(player.attackStep->to == player.actor.followPoint());
    }
    // One that walks holds the whole of its step, from where it began to where it ended.
    f.inputs[3] = {};
    f.inputs[3].move = {{0, 1}, 1};
    const Vec3 start = f.players[0].actor.followPoint();
    f.step();
    REQUIRE(f.players[0].attackStep);
    CHECK(f.players[0].attackStep->from == start);
    CHECK(f.players[0].attackStep->to == f.players[0].actor.followPoint());
    CHECK(f.players[0].attackStep->to.z > start.z);
    f.inputs[3] = {};
    f.inputs[3].attack = true;
    REQUIRE(f.players[0].transport.begin(Vec3{20, 0, 0}));
    f.players[0].attackStep = PlayerRuntime::AttackStep{Vec3{999}, Vec3{999}};
    queries = 0;
    f.step();
    CHECK(queries == 2); // the fade does not stop the motion, nor its floor probes
    REQUIRE(f.players[0].attackStep);
    CHECK(f.players[0].attackStep->to == f.players[0].actor.followPoint());
    // A member that does not step holds none.
    f.players[1].life = PlayerLife::InTower;
    f.step();
    CHECK(f.players[0].attackStep);
    CHECK_FALSE(f.players[1].attackStep);
}

TEST_CASE("cursor facing survives backward movement and strafe without overriding cutscene holds",
          "[controls][cursor][party-motion]") {
    Fixture f;
    f.inputs[3].aimDirection = Vec3{1, 0, 0};
    f.inputs[3].move = {{0, -1}, 1};
    f.step();
    CHECK(f.players[0].actor.position().x < 0);
    CHECK(f.players[0].actor.yaw() == Approx(glm::half_pi<f32>()));
    f.inputs[3].move = {{1, 0}, 1};
    f.step();
    CHECK(f.players[0].actor.position().z < 0);
    const Vec3 before = f.players[0].actor.position();
    const f32 yaw = f.players[0].actor.yaw();
    f.inputs[3].aimDirection = Vec3{-1, 0, 0};
    f.step(true);
    CHECK(f.players[0].actor.position() == before);
    CHECK(f.players[0].actor.yaw() == yaw);
}

TEST_CASE("delayed guest mouse directions cannot reverse forward and strafe movement",
          "[netplay][controls][cursor][party-motion]") {
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& actor = f.players[0].actor;
    const Vec3 displayed{0};
    WorldCamera camera;
    camera.position = {0, 20, -20};
    camera.pitch = glm::quarter_pi<f32>();
    const Mat4 clip = WorldCamera::projection(glm::radians(60.0f), 16.0f / 9) * camera.view();
    const Vec4 projected = clip * Vec4{displayed + Vec3{0, 0, 15}, 1};
    PlayInput input;
    input.aimDirection =
        cursorAimDirection((Vec2{projected} / projected.w + Vec2{1}) * 0.5f, clip, displayed);
    REQUIRE(input.aimDirection);
    CHECK(input.aimDirection->z == Approx(1));
    Vec3 expected{0, 0, 1};
    input.move = {{0, 1}, 1};
    SECTION("forward") {}
    SECTION("backward") {
        input.move.direction = {0, -1};
        expected = {0, 0, -1};
    }
    SECTION("left strafe") {
        input.move.direction = {-1, 0};
        expected = {-1, 0, 0};
    }
    SECTION("right strafe") {
        input.move.direction = {1, 0};
        expected = {1, 0, 0};
    }
    const auto wire = InputPacket::encode(std::array{SessionInputs::command(input, 1, 0, 1, 3)});
    REQUIRE(wire);
    const auto decoded = InputPacket::decode(*wire);
    REQUIRE(decoded);
    f.inputs[3] = SessionInputs::playInput(decoded->front());
    // The host has advanced beyond the old one-unit aim point, and also sideways.
    // Reusing that world point would turn the character back toward the stale snapshot.
    actor.place({7, 0, 10});
    for (s32 tick = 0; tick < 30; ++tick) {
        const Vec3 before = actor.position();
        f.step();
        const Vec3 step = actor.position() - before;
        CHECK(glm::dot(step, expected) > 0);
        CHECK(glm::length(glm::cross(step, expected)) < 0.0001f);
        CHECK(actor.yaw() == Approx(0).margin(0.0001f));
    }
}

TEST_CASE("contact segments preserve attempted movement and replace camera replays",
          "[party-motion][alpha-contact-target]") {
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    f.inputs[3].move = {glm::normalize(Vec2{1, 1}), 1};
    const Vec3 origin = player.actor.followPoint();
    std::vector<Vec3> attempted;
    f.events.resolveMovement = [&](usize i, const Vec3& from, const Vec3& to,
                                   bool) -> CreatureStep {
        REQUIRE(i == 0);
        REQUIRE(player.attackStep);
        CHECK(player.attackStep->from == origin);
        CHECK(player.attackStep->to == to + origin);
        attempted.push_back(to);
        return {from + (to - from) * 0.5f};
    };
    std::vector<Vec3> limited;
    f.events.limitMovement = [&](usize i, const Vec3& from, const Vec3& to) {
        REQUIRE(i == 0);
        REQUIRE(attempted.size() == 1);
        REQUIRE(player.attackStep);
        CHECK(player.attackStep->to == attempted[0] + origin);
        limited.push_back(to);
        return Vec3{from.x, to.y, to.z};
    };
    f.step();
    // The limit is asked where the creatures left the step and, that being cut, of the step as
    // it came to them, which they then meet once more.
    REQUIRE(limited.size() == 2);
    CHECK(limited[0] == attempted[0] * 0.5f);
    CHECK(limited[1] == attempted[0]);
    REQUIRE(attempted.size() == 2);
    CHECK(attempted[0].x > 0);
    CHECK(attempted[1].x == 0);
    CHECK(attempted[1].z == Approx(attempted[0].z));
    CHECK(player.actor.position() == attempted[1] * 0.5f);
    // The step stays as the limit left it, before the creatures took half of it.
    REQUIRE(player.attackStep);
    CHECK(player.attackStep->from == origin);
    CHECK(player.attackStep->to == attempted[1] + origin);
}

TEST_CASE("cursor over the player preserves facing and forward movement without aim assist",
          "[controls][cursor][party-motion]") {
    Fixture f;
    auto& actor = f.players[0].actor;
    actor.faceToward({10, 0, 0});
    f.inputs[3].aimDirection = Vec3{0};
    f.inputs[3].move = {{0, 1}, 1};
    f.step();
    CHECK(actor.yaw() == Approx(glm::half_pi<f32>()));
    CHECK(actor.position().x > 0);
    CHECK(actor.position().z == Approx(0).margin(0.0001));
    CHECK(f.players[0].cursorAiming);
}

TEST_CASE("turbo steering uses the action turn allowance for both cursor and stick input",
          "[party-motion][alpha-turbo-steering][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    for (const bool full : {false, true}) {
        for (const bool cursor : {false, true}) {
            CAPTURE(full, cursor);
            Fixture f;
            f.players[1].life = PlayerLife::InTower;
            auto& player = f.players[0];
            player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
            REQUIRE(player.figure);
            f.events.advanceTurbo = [](usize, s32, f32) {};
            f.events.perform = [](usize, PartyMotion::Action) {};
            // Two updates in, the turbo's own pace (none) governs the step.
            for (s32 update = 0; update < 2; ++update) {
                player.figure->animate(0, 2, 1.0f / 30.0f,
                                       full ? PlayerDeed::TurboFull : PlayerDeed::TurboStrong);
            }
            REQUIRE(player.figure->animator().turboing());
            REQUIRE(player.figure->animator().turnScale() == Approx(full ? 0.25f : 1.0f));
            if (cursor) {
                f.inputs[3].aimDirection = Vec3{1, 0, 0};
            } else {
                f.inputs[3].move = {{1, 0}, 1};
            }
            const Vec3 before = player.actor.position();
            f.step();
            CHECK(player.actor.position() == before);
            // PlayerMotion clamps the yaw change to 900 degrees/second times
            // A4C (.25 full/1 half), not a fraction of the angle still to turn.
            // Mouse aim consumes that allowance even without a movement key.
            const f32 limit = glm::radians(900.0f) / 30.0f * (full ? 0.25f : 1.0f);
            CHECK(player.actor.yaw() == Approx(limit));
        }
    }
}

TEST_CASE("a fresh turbo or potion press reaches a player already winding up a ranged attack",
          "[party-motion][attack-interrupt][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    for (const auto source : {PlayerDeed::Attack, PlayerDeed::StrongAttack}) {
        for (const bool potion : {false, true}) {
            CAPTURE(source, potion);
            Fixture f;
            f.players[1].life = PlayerLife::InTower;
            auto& player = f.players[0];
            player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
            REQUIRE(player.figure);
            player.turbo.add(TurboMeter::kFull);
            player.actor.save().progress().inventory.addPotions(1, 1);
            f.events.advanceTurbo = [](usize, s32, f32) {};
            f.events.perform = [](usize, PartyMotion::Action) {};
            player.figure->animate(0, 2, 1.0f / 30.0f, source);
            const auto& animator = player.figure->animator();
            REQUIRE(animator.action() == (source == PlayerDeed::Attack
                                              ? PlayerAnimator::Action::Throw
                                              : PlayerAnimator::Action::StrongThrow));
            auto& input = f.inputs[3];
            input.attack = true; // held primary input must not swallow the new press
            input.usePotion = potion;
            input.turboAttackPressed = !potion;
            f.step();
            REQUIRE(animator.action() == (potion ? PlayerAnimator::Action::UsePotion
                                                 : PlayerAnimator::Action::TurboFull));
            CHECK(animator.turboBegan() == !potion);
            CHECK(animator.damageProtected() == !potion);
            CHECK_FALSE(animator.potionUsed()); // only its release can consume inventory
            input.usePotion = false;
            input.turboAttackPressed = false;
            const auto phase = animator.action();
            f.step();
            CHECK(animator.action() == phase);
            CHECK_FALSE(animator.turboBegan());
        }
    }
}

TEST_CASE("a moving spin passes directly into its class finisher without a planted gap",
          "[party-motion][alpha-spin-finisher][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    f.events.attackDeed = [](usize, bool, bool, const Vec3&) { return PlayerDeed::MeleeSlow; };
    f.events.meleeSense = [](usize, bool, const Vec3&) { return MeleeSense{}; };
    const auto& animator = player.figure->animator();
    const auto animate = [&](PlayerDeed deed) { player.figure->animate(1, 2, 1.0f / 30.0f, deed); };
    animate(PlayerDeed::Melee);
    for (s32 tap = 1; tap < 3; ++tap) {
        const auto swing = animator.action();
        animate(PlayerDeed::None);
        animate(PlayerDeed::Melee);
        for (s32 tick = 0; tick < 120 && animator.action() == swing; ++tick) {
            animate(PlayerDeed::Melee);
        }
        REQUIRE(animator.action() != swing);
    }
    REQUIRE(animator.meleeChain() == 3);
    const auto swing = animator.action();
    animate(PlayerDeed::None);
    animate(PlayerDeed::MeleeSlow);
    for (s32 tick = 0; tick < 120 && animator.action() == swing; ++tick) {
        animate(PlayerDeed::None);
    }
    REQUIRE(animator.action() == PlayerAnimator::Action::Spin);
    // The quick swing the spin cut in after paces the first step (the spin's own pace governs
    // from the update after next), the spin the rest.
    REQUIRE(animator.moveScale() == PlayerAnimator::kQuickMeleePace);
    f.inputs[3].move = {{0, 1}, 1};
    f.inputs[3].strongAttack = true;
    for (s32 tick = 0; tick < 120 && animator.action() == PlayerAnimator::Action::Spin; ++tick) {
        const Vec3 before = player.actor.position();
        f.step();
        const f32 pace = tick == 0 ? PlayerAnimator::kQuickMeleePace : 0.5f;
        CHECK(glm::distance(before, player.actor.position()) ==
              Approx(player.actor.speed() * pace / 30.0f).margin(0.0001f));
    }
    REQUIRE(animator.action() == PlayerAnimator::Action::PowerMed);
    const Vec3 before = player.actor.position();
    f.step();
    CHECK(glm::distance(before, player.actor.position()) ==
          Approx(player.actor.speed() * 0.5f / 30.0f).margin(0.0001f));
}

TEST_CASE("full turbo turns at a fixed native angular speed without wrapping or overshooting",
          "[party-motion][alpha-turbo-steering][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    struct Turn {
        f32 from;
        f32 to;
    };
    const std::array turns{Turn{0, glm::half_pi<f32>()}, Turn{0, 0.03f}, Turn{3.1f, -3.1f},
                           Turn{-3.1f, 3.1f}};
    test::FakeRenderDevice device;
    for (const s32 rate : {30, 60, 120}) {
        for (const bool cursor : {false, true}) {
            for (const auto& turn : turns) {
                CAPTURE(rate, cursor, turn.from, turn.to);
                Fixture f;
                f.players[1].life = PlayerLife::InTower;
                auto& player = f.players[0];
                player.actor.turnTo(turn.from);
                player.figure =
                    PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
                REQUIRE(player.figure);
                f.events.advanceTurbo = [](usize, s32, f32) {};
                f.events.perform = [](usize, PartyMotion::Action) {};
                f.events.select = [](usize, const SelectorInput&, s32) {};
                // Two updates in, the turbo's own pace (none) governs the step.
                player.figure->animate(0, 2, 1.0f / 30.0f, PlayerDeed::TurboFull);
                player.figure->animate(0, 2, 1.0f / 30.0f, PlayerDeed::TurboFull);
                const Vec2 toward{std::sin(turn.to), std::cos(turn.to)};
                if (cursor) {
                    f.inputs[3].aimDirection = Vec3{toward.x, 0, toward.y};
                } else {
                    f.inputs[3].move = {toward, 1};
                }
                const f32 delta = std::remainder(turn.to - turn.from, glm::two_pi<f32>());
                for (s32 tick = 1; tick <= rate / 30; ++tick) {
                    PartyMotion::step(f.players, f.inputs, false, 0, 1,
                                      1.0f / static_cast<f32>(rate), f.collision, f.level);
                    const f32 limit = glm::radians(900.0f) * 0.25f * static_cast<f32>(tick) /
                                      static_cast<f32>(rate);
                    const f32 expected = turn.from + std::clamp(delta, -limit, limit);
                    CHECK(std::remainder(player.actor.yaw() - expected, glm::two_pi<f32>()) ==
                          Approx(0.0f).margin(0.000001f));
                    CHECK(player.actor.position() == Vec3{0});
                }
            }
        }
    }
}

TEST_CASE("mouse turbo steering respects Spell Storm's native frame eleven rotation lock",
          "[party-motion][alpha-turbo-steering][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/SOR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    auto save = player.actor.save();
    save.character = 6;
    player.actor.spawn(3, save, nullptr, Vec3{0}, 0);
    player.figure = PlayerFigure::load(device, root, save, Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    player.figure->animate(0, 2, 1.0f / 30.0f, PlayerDeed::TurboFull);
    const auto& animator = player.figure->animator();
    REQUIRE(animator.action() == PlayerAnimator::Action::TurboFull);
    f.inputs[3].aimDirection = Vec3{1, 0, 0};
    f.inputs[3].move = {{0, 1}, 1};
    f.step();
    CHECK(player.actor.yaw() == Approx(glm::radians(900.0f) / 30.0f * 0.25f));
    for (s32 tick = 0; tick < 90 && animator.player().frame() <= 11.0f; ++tick) {
        player.figure->animate(0, 2, 1.0f / 30.0f, PlayerDeed::None);
    }
    REQUIRE(animator.action() == PlayerAnimator::Action::TurboFull);
    REQUIRE(animator.player().frame() > 11.0f);
    REQUIRE(animator.turnScale() == 0.0f);
    const Vec3 before = player.actor.position();
    const f32 yaw = player.actor.yaw();
    f.inputs[3].aimDirection = Vec3{-1, 0, 0};
    for (s32 tick = 0; tick < 3; ++tick) {
        f.step();
        CHECK(player.actor.yaw() == yaw);
        CHECK(player.actor.position() == before);
    }
}

TEST_CASE("cursor-relative forward input runs at full-stick pace without changing strafe controls",
          "[controls][cursor][party-motion][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    Input keyboard;
    keyboard.setKey(Key::W, true);
    auto& input = f.inputs[3];
    input.move = readMoveInput(keyboard, PlayBindings{}, true, kNoPad);
    REQUIRE(input.move.magnitude == 1.0f);
    input.aimDirection = Vec3{1, 0, 0};
    bool shouldRun = true;
    SECTION("W runs toward the cursor") {}
    SECTION("a full stick still runs") {
        input.aimDirection.reset();
    }
    SECTION("the explicit strafe modifier retains the forward strafe") {
        input.strafe = true;
        shouldRun = false;
    }
    SECTION("forward shooting retains its moving attack") {
        input.attack = true;
        shouldRun = false;
    }
    SECTION("backward movement keeps its backward strafe") {
        input.move.direction = Vec2{0, -1};
        shouldRun = false;
    }
    SECTION("left movement keeps its side strafe") {
        input.move.direction = Vec2{-1, 0};
        shouldRun = false;
    }
    SECTION("right movement keeps its side strafe") {
        input.move.direction = Vec2{1, 0};
        shouldRun = false;
    }
    for (s32 frame = 0; frame < 120; ++frame) {
        f.step();
    }
    const auto& animator = player.figure->animator();
    CHECK(animator.running() == shouldRun);
    CHECK(animator.strafing() == !shouldRun);
    const f32 pace = shouldRun ? PlayerAnimator::kRunPace : PlayerAnimator::kStrafePace;
    CHECK(animator.moveScale() == Approx(pace));
    const Vec3 before = player.actor.position();
    const f32 yaw = player.actor.yaw();
    f.step();
    CHECK(glm::distance(before, player.actor.position()) ==
          Approx(player.actor.speed() * pace / 30.0f).margin(0.0001f));
    if (input.aimDirection) {
        const Vec3 toward = *input.aimDirection;
        CHECK(player.actor.yaw() == Approx(std::atan2(toward.x, toward.z)));
    } else {
        CHECK(player.actor.yaw() == yaw);
    }
}

TEST_CASE("a damage flash expires after two simulation frames without holding controls",
          "[game][screens][party-motion]") {
    Fixture f;
    f.players[0].hitFlashTicks = 4;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.step();
    CHECK(f.players[0].hitFlashTicks == 2);
    CHECK(f.players[0].actor.position().z > 0);
    f.step();
    CHECK(f.players[0].hitFlashTicks == 0);
    f.step();
    CHECK(f.players[0].hitFlashTicks == 0);
}

TEST_CASE("transport keeps its player moving through the fade and clears on death",
          "[party-motion][transporters]") {
    Fixture f;
    REQUIRE(f.players[0].transport.begin(Vec3{20, 0, 0}));
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.inputs[3].usePotion = true;
    f.inputs[1].move = MoveInput{Vec2{0, 1}, 1};
    f.step();
    // DoTransporter never stops PlayerMotion: the stick carries the player through both
    // halves of the fade, and only the warp frame moves them elsewhere.
    CHECK(f.players[0].actor.position().z > 0);
    CHECK(f.players[0].actor.moving());
    CHECK(f.players[1].actor.position().z > 0);
    f.players[0].life = PlayerLife::Dying;
    f.step();
    // With no figure to play its death, it is gone at once, and says so once.
    CHECK(f.players[0].life == PlayerLife::InTower);
    CHECK(f.fallen == std::vector<usize>{0});
    f.step();
    CHECK(f.fallen == std::vector<usize>{0});
    CHECK_FALSE(f.players[0].transport.active());
    CHECK(f.players[0].transport.alpha() == 1.0f);
}

TEST_CASE("stationary attacks face assisted targets without overriding movement or strafe",
          "[game][screens][party-motion][target-assist]") {
    Fixture f;
    f.inputs[3].attack = true;
    f.events.aim = [](usize) { return std::optional<Vec3>{{5, 3, 10}}; };
    f.step();
    REQUIRE(f.players[0].actor.yaw() == Approx(std::atan2(5.0f, 10.0f)));
    REQUIRE(f.players[0].actor.position() == Vec3{0});
    f.inputs[3].move = MoveInput{Vec2{-1, 0}, 1};
    f.step();
    REQUIRE(f.players[0].actor.yaw() == Approx(-std::numbers::pi_v<f32> / 2));
    f.inputs[3].move = {};
    f.inputs[3].strafe = true;
    f.step();
    REQUIRE(f.players[0].actor.yaw() == Approx(-std::numbers::pi_v<f32> / 2));
}

TEST_CASE("party motion consults the shared-view limit before reporting moved subjects",
          "[game][party-motion][camera-limit]") {
    Fixture f;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.events.limitMovement = [](usize, const Vec3& before, const Vec3& after) {
        return after.z <= before.z ? after : before;
    };
    const auto before = f.players[0].actor.position();
    const auto subjects = f.step();
    REQUIRE(f.players[0].actor.position().z == before.z);
    REQUIRE(subjects[0].feet == f.players[0].actor.position());
    f.inputs[3].move.direction.y = -1;
    f.step();
    REQUIRE(f.players[0].actor.position().z < before.z);
}

TEST_CASE("the shared-view limit holds a pinball too, which takes the view's edge for a hit",
          "[game][party-motion][camera-limit][combo]") {
    Fixture f;
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.limitMovement = [](usize, const Vec3& before, const Vec3& after) {
        return after.z <= before.z ? after : before;
    };
    PartyCombo::begin(f.players, 0, 1);
    f.players[0].combo.grabberClass = ComboMove::kWarrior;
    f.players[1].combo.grabberClass = ComboMove::kWarrior;
    f.players[1].combo.role = ComboRole::Thrown;
    f.players[1].combo.ticksLeft = ComboMove::kFlightTicks;
    f.players[1].actor.turnTo(0.0f); // along +z, which the view refuses
    const Vec3 before = f.players[1].actor.position();
    f.step();
    CHECK(f.players[1].actor.position().z == Approx(before.z));
    CHECK(f.players[1].actor.yaw() == Approx(ComboMove::kBounceTurn));
}

TEST_CASE("super shot keeps the player's facing instead of turning toward assisted targets",
          "[game][party-motion][alpha-combat]") {
    Fixture f;
    f.inputs[3].attack = true;
    f.events.perform = [](usize, PartyMotion::Action) {};
    f.events.attackDeed = [](usize, bool, bool, const Vec3&) { return PlayerDeed::SuperShot; };
    f.events.aim = [](usize) { return std::optional<Vec3>{{5, 3, 10}}; };
    f.step();
    CHECK(f.players[0].actor.yaw() == Approx(0));
}

TEST_CASE("held strong ranged input keeps the stance's stride two updates, then stands for the "
          "throw",
          "[game][party-motion][alpha-combat][assets]") {
    // The strong throw's own pace, like every action's, governs the step two updates after it
    // begins (DoPlayerAction keys it on its entry action, 0x800AC0A0; PlayerMotion reads it at
    // 0x80081C08, before that call's DoPlayerAction).
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    f.events.attackDeed = [](usize, bool, bool, const Vec3&) { return PlayerDeed::StrongAttack; };
    f.inputs[3].strongAttack = true;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    const f32 stride = player.actor.speed() * player.figure->animator().moveScale() / 30.0f;
    REQUIRE(stride > 0);
    bool finished = false;
    for (s32 frame = 0; frame < 120; ++frame) {
        CAPTURE(frame);
        const Vec3 before = player.actor.position();
        f.step();
        if (frame == 0) {
            REQUIRE(player.figure->animator().strongThrowing());
        }
        if (frame < 2) {
            CHECK(player.actor.position().z - before.z == Approx(stride));
        } else {
            CHECK(player.actor.position() == before);
        }
        if (!player.figure->animator().strongThrowing()) {
            REQUIRE(frame > 0);
            finished = true;
            break;
        }
    }
    CHECK(finished);
}

TEST_CASE(
    "a close attack asked while walking keeps the walk's stride for two updates, then its own",
    "[game][party-motion][melee][assets]") {
    // PlayerMotion steps by the pace DoPlayerAction left the call before (0x80081C08), which it
    // keyed on the action it was entered with (0x800AC0A0): the swing's own pace comes two
    // updates after it is asked.
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    const PlayerDeed deed = GENERATE(PlayerDeed::Melee, PlayerDeed::MeleeSlow);
    CAPTURE(deed);
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    f.events.attackDeed = [deed](usize, bool, bool, const Vec3&) { return deed; };
    constexpr f32 kWalk = 0.6f; // under PlayerAnimator::kRunMagnitude
    f.inputs[3].move = MoveInput{Vec2{0, 1}, kWalk};
    for (s32 frame = 0; frame < 3; ++frame) {
        f.step();
    }
    REQUIRE(player.figure->animator().action() == PlayerAnimator::Action::Walk1);
    const f32 walkPace = player.figure->animator().moveScale();
    REQUIRE(walkPace == 1.0f);
    const f32 stride = player.actor.speed() * kWalk * walkPace / 30.0f;
    f.inputs[3].attack = true;
    for (s32 update = 1; update <= 2; ++update) {
        CAPTURE(update);
        const Vec3 before = player.actor.position();
        f.step();
        REQUIRE(player.figure->animator().meleeing());
        CHECK(player.actor.position().z - before.z == Approx(stride));
        CHECK(player.actor.position().x == Approx(0).margin(0.0001f));
        CHECK(player.actor.yaw() == Approx(0));
    }
    const f32 ownPace = deed == PlayerDeed::Melee ? PlayerAnimator::kQuickMeleePace : 0.0f;
    for (s32 update = 3; update <= 5; ++update) {
        CAPTURE(update);
        const Vec3 before = player.actor.position();
        f.step();
        REQUIRE(player.figure->animator().meleeing());
        CHECK(player.actor.position().z - before.z ==
              Approx(player.actor.speed() * kWalk * ownPace / 30.0f).margin(1e-6f));
    }
}

TEST_CASE("automatic melee uses unpressed walking contacts and the sparse player's own controls",
          "[party-motion][auto-melee][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    auto& player = f.players[0];
    f.players[1].life = PlayerLife::InTower;
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    auto& input = f.inputs[3];
    input.move = {{0, 1}, 1};
    s32 automaticQueries = 0;
    s32 contacts = 0;
    s32 ranged = 0;
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [&](usize, PartyMotion::Action action) {
        contacts += action == PartyMotion::Action::Melee ? 1 : 0;
        ranged += action == PartyMotion::Action::ThrowWeapon ||
                          action == PartyMotion::Action::StrongThrow ||
                          action == PartyMotion::Action::SuperShot ||
                          action == PartyMotion::Action::ItemAttack
                      ? 1
                      : 0;
    };
    f.events.automaticMeleeDeed = [&](usize index, const Vec3& facing) {
        CHECK(index == 0);
        CHECK(facing == Vec3{0, 0, 1});
        ++automaticQueries;
        return PlayerDeed::AutoMelee;
    };
    f.events.meleeSense = [](usize index, bool held, const Vec3& facing) {
        CHECK(index == 0);
        CHECK_FALSE(held);
        CHECK(facing == Vec3{0, 0, 1});
        return MeleeSense{};
    };
    bool eligible = true;
    bool held = false;
    SECTION("walking and running need no attack button") {}
    SECTION("the assigned player alone may opt out") {
        player.actor.save().autoAttack = false;
        eligible = false;
    }
    SECTION("a different lane's input does not control this player") {
        input.move = {};
        f.inputs[0].move = {{0, 1}, 1};
        eligible = false;
    }
    SECTION("standing") {
        input.move = {};
        eligible = false;
    }
    SECTION("explicit strafe") {
        input.strafe = true;
        eligible = false;
    }
    SECTION("cutscene hold") {
        held = true;
        eligible = false;
    }
    SECTION("damage reaction") {
        player.reaction = PlayerDeed::Flinch;
        eligible = false;
    }
    SECTION("a buffered input edge") {
        input.attackPressed = true;
        eligible = false;
    }
    SECTION("cursor-forward run") {
        input.aimDirection = Vec3{0, 0, 1};
    }
    SECTION("cursor sidestep") {
        input.aimDirection = Vec3{0, 0, 1};
        input.move.direction = {1, 0};
        eligible = false;
    }
    SECTION("already throwing") {
        player.figure->animate(0, 2, 1.0f / 30.0f, PlayerDeed::Attack);
        eligible = false;
    }
    const Vec3 before = player.actor.position();
    const f32 walkPace = player.figure->animator().moveScale();
    f.step(held);
    CHECK(automaticQueries == (eligible ? 1 : 0));
    CHECK(player.figure->animator().meleeing() == eligible);
    CHECK(player.figure->animator().meleeChain() == 0);
    if (eligible) {
        // The swing is decided once the step is taken, so the step goes at the walk's pace, and
        // so does the next: the swing's own pace governs the step two updates on.
        CHECK(player.actor.position().z - before.z ==
              Approx(player.actor.speed() * walkPace / 30.0f));
        const Vec3 deciding = player.actor.position();
        f.step(held);
        REQUIRE(player.figure->animator().meleeing());
        CHECK(player.actor.position().z - deciding.z ==
              Approx(player.actor.speed() * walkPace / 30.0f));
        input.move = {};
        for (s32 frame = 0; frame < 45; ++frame) {
            f.step();
        }
        CHECK(contacts == 1);
        CHECK(ranged == 0);
        CHECK(automaticQueries == 1);
    }
}

TEST_CASE("an unpressed walk swings in the update whose step brings a creature within a swing",
          "[party-motion][auto-melee][assets]") {
    // PlayerMotion forces Auto Attack's swing after the step, from where it ended (PlayerGetTarget
    // at 0x80082B88, the forced swing at 0x80083040-0x800830D0).
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    auto& player = f.players[0];
    f.players[1].life = PlayerLife::InTower;
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    const f32 stride = player.actor.speed() * player.figure->animator().moveScale() / 30.0f;
    REQUIRE(stride > 0);
    // Something to strike lies past half of the walk's first step.
    s32 asked = 0;
    f.events.automaticMeleeDeed = [&](usize, const Vec3&) {
        ++asked;
        return player.actor.position().z > 0.5f * stride ? PlayerDeed::AutoMelee : PlayerDeed::None;
    };
    f.inputs[3].move = {{0, 1}, 1};
    f.step();
    CHECK(asked == 1);
    CHECK(player.figure->animator().meleeing());
}

TEST_CASE("a quick swing selects along desired movement without rotating the locked body",
          "[party-motion][melee][target-assist]") {
    Fixture f;
    f.inputs[3].attack = true;
    f.inputs[3].move = {{0, -1}, 1};
    f.events.attackDeed = [](usize, bool, bool, const Vec3& facing) {
        CHECK(facing.x == Approx(0).margin(0.0001f));
        CHECK(facing.z == Approx(-1));
        return PlayerDeed::Melee;
    };
    f.step();
    CHECK(f.players[0].actor.yaw() == Approx(0));
    f.inputs[3].strafe = true;
    f.events.attackDeed = [](usize, bool, bool, const Vec3& facing) {
        CHECK(facing == Vec3{0, 0, 1});
        return PlayerDeed::Melee;
    };
    f.step();
}

TEST_CASE("camera clipping preserves a diagonal step along the screen edge",
          "[game][party-motion][camera-limit]") {
    Fixture f;
    f.inputs[3].move = MoveInput{glm::normalize(Vec2{1, 1}), 1};
    f.events.limitMovement = [](usize, const Vec3& before, const Vec3& after) {
        return Vec3{before.x, after.y, after.z};
    };
    const auto subjects = f.step();
    CHECK(f.players[0].actor.position().x == Approx(0));
    CHECK(f.players[0].actor.position().z > 0);
    CHECK(subjects[0].feet == f.players[0].actor.position());
}

TEST_CASE("party motion resolves creatures before camera limits and snapshots",
          "[game][party-motion][collision]") {
    Fixture f;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.events.resolveMovement = [](usize, const Vec3& from, const Vec3& to, bool) -> CreatureStep {
        return {Vec3{from.x, to.y, from.z}};
    };
    f.events.limitMovement = [](usize, const Vec3& from, const Vec3& to) {
        CHECK(from == to);
        return to;
    };
    const auto subjects = f.step();
    CHECK(f.players[0].actor.position() == Vec3{0});
    CHECK(subjects[0].feet == Vec3{0});
}

TEST_CASE("the shared view holds a step as the creatures met it, so they slow a charge once",
          "[game][party-motion][camera-limit][charge]") {
    // The original limits the step to the view (0x8008228C) before PlayerCollideItems runs a
    // charge on into the swarm at three quarters of it (0x80082724-0x80082760), once.
    const auto walk = MoveInput{glm::normalize(Vec2{1, 1}), 1};
    Fixture open;
    open.players[1].life = PlayerLife::InTower;
    open.inputs[3].move = walk;
    open.step();
    const f32 stride = open.players[0].actor.position().z;
    REQUIRE(stride > 0);
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    f.inputs[3].move = walk;
    f.events.resolveMovement = [](usize, const Vec3& from, const Vec3& to, bool) -> CreatureStep {
        const Vec3 step = to - from;
        return {from + Vec3{0.75f * step.x, step.y, 0.75f * step.z}};
    };
    // An edge of the view that refuses any step along x.
    f.events.limitMovement = [](usize, const Vec3& from, const Vec3& to) {
        return Vec3{from.x, to.y, to.z};
    };
    f.step();
    CHECK(f.players[0].actor.position().x == Approx(0.0f).margin(1e-6f));
    CHECK(f.players[0].actor.position().z == Approx(0.75f * stride));
}

TEST_CASE("collision corrections cannot push a player through a level wall",
          "[game][party-motion][collision][push-wall]") {
    Fixture f;
    CollisionTriangle floor;
    floor.vertices = {Vec3{-10, 0, -10}, Vec3{10, 0, -10}, Vec3{0, 0, 10}};
    floor.normal = Vec3{0, 1, 0};
    CollisionTriangle wall;
    wall.vertices = {Vec3{1, 0, -10}, Vec3{1, 10, -10}, Vec3{1, 0, 10}};
    wall.normal = Vec3{-1, 0, 0};
    f.collision.build({floor, wall});
    SECTION("large creature or fixture correction crosses a thin wall") {
        f.events.resolveMovement = [](usize i, const Vec3&, const Vec3& to, bool) -> CreatureStep {
            return {i == 0 ? to + Vec3{4, 0, 0} : to};
        };
    }
    SECTION("another party member crowds the player against the wall") {
        f.players[1].actor.place(Vec3{-0.5f, 0, 0});
    }
    const auto subjects = f.step();
    CHECK(f.players[0].actor.position().x <= 1 - f.players[0].actor.radius() + 0.001f);
    CHECK(f.players[0].actor.position().y == Approx(0));
    CHECK(subjects[0].feet == f.players[0].actor.position());
}

TEST_CASE("creature corrections stay on the Desert entrance walkway",
          "[game][party-motion][collision][push-wall][assets]") {
    const auto dir = test::assetOrSkip("LEVELS/LEVELC1/WORLDS.PS2").parent_path();
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    Fixture f;
    REQUIRE(f.collision.load(dir, layout));
    f.players[1].life = PlayerLife::InTower;
    // The first authored General stands on this narrow bridge, between the start
    // and the main island. Both lateral pushes must preserve the walkable surface.
    for (const f32 direction : {-1.0f, 1.0f}) {
        f.players[0].actor.place(Vec3{-60.875f, 0.7265625f, 29.8125f});
        f.players[0].actor.settle(f.collision);
        const f32 startHeight = f.players[0].actor.position().y;
        f.events.resolveMovement = [direction](usize i, const Vec3&, const Vec3& to,
                                               bool) -> CreatureStep {
            return {i == 0 ? to + Vec3{direction * 4, 0, 0} : to};
        };
        for (s32 tick = 0; tick < 30; ++tick) {
            f.step();
            const Vec3 at = f.players[0].actor.position();
            CAPTURE(direction, tick, at.x, at.y, at.z);
            REQUIRE(at.y >= startHeight - 0.1f);
            REQUIRE(f.collision.floorAt(at, 1.5f, 3, PlayerActor::kFloorEdgeReach).has_value());
        }
    }
}

TEST_CASE("party motion routes sparse input ids and snapshots after movement",
          "[game][screens][party-motion]") {
    Fixture f;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.inputs[3].usePotion = true;
    f.inputs[3].shieldPotion = true;
    f.inputs[1].strongAttack = true; // Missing artwork must not dereference a null figure.
    f.players[0].rammed.push_back(42);
    const auto subjects = f.step();
    REQUIRE(f.calls == std::vector<std::string>{"help0", "help0", "select0", "select1"});
    REQUIRE(f.players[0].actor.position().z > 0);
    REQUIRE(f.players[1].actor.position().z == 0);
    REQUIRE(subjects.size() == 2);
    REQUIRE(subjects[0].feet == f.players[0].actor.position());
    REQUIRE(subjects[0].follow == f.players[0].actor.followPoint());
    REQUIRE(f.players[0].rammed.empty());
    f.players[0].actor.place(Vec3{99, 0, 99});
    REQUIRE(subjects[0].feet.z != 99);
}

TEST_CASE("party motion holds input and consumes reactions without advancing missing figures",
          "[game][screens][party-motion]") {
    Fixture f;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.inputs[3].usePotion = true;
    f.players[0].reaction = PlayerDeed::Flinch;
    f.players[1].life = PlayerLife::Dying;
    f.step();
    REQUIRE(f.calls == std::vector<std::string>{"select0"});
    f.calls.clear();
    REQUIRE(f.players[0].actor.position().z == 0);
    REQUIRE(f.players[0].reaction == PlayerDeed::None);
    REQUIRE(f.players[1].life == PlayerLife::InTower);
    f.step(true);
    REQUIRE(f.calls.empty());
    REQUIRE(f.players[0].actor.position().z == 0);
    f.step();
    REQUIRE(f.players[0].actor.position().z > 0);
    REQUIRE(f.calls == std::vector<std::string>{"help0", "select0"});
}

TEST_CASE("party motion ignores invalid player ids", "[game][screens][party-motion]") {
    Fixture f;
    f.players[0].actor.spawn(-1, {}, nullptr, Vec3{0}, 0);
    f.players[1].actor.spawn(4, {}, nullptr, Vec3{0}, 0);
    f.step();
    REQUIRE(f.calls.empty());
}

TEST_CASE("a knocked down player can open and toggle inventory without attacking or moving",
          "[party-motion][selector][alpha-inventory][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    auto& player = f.players[0];
    f.players[1].life = PlayerLife::InTower;
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    auto& inventory = player.actor.save().progress().inventory;
    inventory.powerups[0] = {60, powerup::kArmor, 0, DeathRules::kProtection, true};
    PowerupSelector selector;
    f.events.select = [&](usize index, const SelectorInput& input, s32 ticks) {
        REQUIRE(index == 0);
        selector.step(input, inventory, ticks);
    };
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.attackDeed = [](usize, bool, bool, const Vec3&) -> PlayerDeed {
        FAIL_CHECK("knockdown must still block attacks");
        return PlayerDeed::None;
    };
    player.reaction = PlayerDeed::FallBack;
    auto& input = f.inputs[3];
    input.attack = true;
    input.move = {{0, 1}, 1};
    input.selector.up = true;
    f.step();
    REQUIRE(player.figure->animator().reacting());
    input.selector = {};
    for (s32 tick = 0; tick < 20 && !selector.showing(); ++tick) {
        REQUIRE(player.figure->animator().reacting());
        f.step();
    }
    REQUIRE(selector.showing());
    REQUIRE(player.figure->animator().reacting());
    input.selector.up = true;
    f.step();
    CHECK_FALSE(inventory.powerups[0].on);
    CHECK(player.actor.position() == Vec3{0});
    CHECK(player.figure->animator().reacting());
    f.step(true);
    CHECK_FALSE(inventory.powerups[0].on); // cutscene/pause still holds the selector
}

TEST_CASE("pending web reactions slow movement without swallowing the escape input",
          "[game][party-motion][player-impact][spider]") {
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.inputs[3].attack = true;
    f.inputs[3].usePotion = true;
    f.step();
    const f32 normalStep = f.players[0].actor.position().z;
    REQUIRE(normalStep > 0);
    f.players[0].actor.place(Vec3{0});
    f.calls.clear();
    for (s32 frame = 0; frame < 120; ++frame) {
        f.players[0].reaction = PlayerDeed::Webbed;
        f.step();
        REQUIRE(f.players[0].actor.position().z == Approx(normalStep * 0.4f * (frame + 1)));
        REQUIRE(f.calls == std::vector<std::string>{"select0"});
        f.calls.clear();
    }
    const Vec3 before = f.players[0].actor.position();
    f.players[0].reaction = PlayerDeed::Webbed;
    f.step(true);
    REQUIRE(f.players[0].actor.position() == before);
    f.players[0].reaction = PlayerDeed::FallBack;
    f.step();
    REQUIRE(f.players[0].actor.position() == before);
}

TEST_CASE("arrival locks movement turning and buttons until the player animation ends",
          "[game][screens][party-motion][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/RED/objects.ngc")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.events.advanceTurbo = [](usize, s32, f32) {};
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save());
    REQUIRE(player.figure != nullptr);
    f.inputs[3].move = MoveInput{Vec2{1, 0}, 1};
    f.inputs[3].usePotion = true;
    f.inputs[3].attack = true;
    const Vec3 start = player.actor.position();
    const f32 yaw = player.actor.yaw();
    s32 frames = 0;
    while (player.figure->animator().entering() && frames < 300) {
        f.calls.clear();
        f.step();
        REQUIRE(player.actor.position() == start);
        REQUIRE(player.actor.yaw() == yaw);
        // The other party member may receive input; the arriving member may not.
        REQUIRE(std::ranges::none_of(
            f.calls, [](const std::string& call) { return call == "help0" || call == "select0"; }));
        ++frames;
    }
    REQUIRE(frames > 10);
    REQUIRE(frames < 300);
    // The entrance still governs the next step, leaving the stick no share of it (A50): the body
    // neither moves nor turns, though its controls are read; the step after goes and turns.
    f.calls.clear();
    f.step();
    REQUIRE(player.actor.position() == start);
    REQUIRE(player.actor.yaw() == yaw);
    REQUIRE(
        std::ranges::any_of(f.calls, [](const std::string& call) { return call == "select0"; }));
    f.step();
    REQUIRE(player.actor.position() != start);
    REQUIRE(player.actor.yaw() != yaw);
}

TEST_CASE("holding turbo produces only one guard and its press takes priority over a slow attack",
          "[game][screens][party-motion][assets][native-guard]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/RED/objects.ngc")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.events.advanceTurbo = [](usize, s32, f32) {};
    auto& player = f.players[0];
    f.players[1].life = PlayerLife::InTower;
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure != nullptr);
    REQUIRE(player.figure->animator().bound());
    auto& input = f.inputs[3];
    input.turbo = true;
    input.defendPressed = true;
    input.strongAttack = true;
    f.step();
    using Action = PlayerAnimator::Action;
    REQUIRE(player.figure->animator().action() == Action::DefendRaise);
    input.defendPressed = false;
    input.strongAttack = false;
    bool blocked = false;
    bool lowered = false;
    for (s32 step = 0; step < 240; ++step) {
        f.step();
        const auto action = player.figure->animator().action();
        blocked = blocked || action == Action::Defend;
        lowered = lowered || action == Action::DefendLower;
    }
    CHECK(blocked);
    CHECK(lowered);
    CHECK(player.figure->animator().action() == Action::Ready);
    CHECK_FALSE(player.figure->animator().guarding());
    input.defendPressed = true;
    f.step();
    CHECK(player.figure->animator().action() == Action::DefendRaise);
}

TEST_CASE("boss impacts reach retail player animations and lock input through recovery",
          "[game][screens][party-motion][player-impact][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/RED/objects.ngc")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    test::FakeRenderDevice device;
    Fixture f;
    PlayerRuntime& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save());
    REQUIRE(player.figure != nullptr);
    REQUIRE(player.figure->animator().bound());
    // Complete the entrance before combat, just as the scene does.
    for (s32 i = 0; i < 120; ++i) {
        player.figure->animate(0, 2, 1.0f / 30);
    }
    REQUIRE(player.figure->animator().action() == PlayerAnimator::Action::Ready);
    player.actor.save().progress().health = 1000;
    PlayerHealth health;
    const PlayerHealth::Events healthEvents{.block = [](f32, f32) {},
                                            .sound = [](std::string_view) {},
                                            .cry = [](std::string_view) {},
                                            .named = [](std::string_view, f32) {},
                                            .learnBlock = {},
                                            .vibrate = {}};
    test::OpponentScript opponents;
    test::ScriptedOpponents opponentHost{opponents};
    opponents.hurt = [&](usize index, f32 damage, HurtKind kind, bool directed,
                         const PlayerImpact& impact) {
        REQUIRE(index == 0); // input id 3 is not party index 3
        health.hurt(f.players[index], damage, kind,
                    directed ? HurtSource::Directed : HurtSource::Undirected, {}, healthEvents,
                    impact);
    };
    CombatBlow blow;
    blow.player = 3;
    blow.damage = 10;
    blow.flags = damage::kKnockDown;
    blow.direction = {0, 0, -1};
    using Action = PlayerAnimator::Action;
    PlayerDeed expected = PlayerDeed::FallBack;
    Action first = Action::FallBack;
    Action recovery = Action::GetUpBack;
    s32 remainingHealth = 990;
    SECTION("a frontal heavy hit knocks the player onto their back") {}
    SECTION("a heavy hit from behind knocks the player onto their face") {
        blow.direction.z = 1;
        expected = PlayerDeed::FallForward;
        first = Action::FallForward;
        recovery = Action::GetUpForward;
    }
    SECTION("a raised guard halves the hit and downgrades falling to recoil") {
        player.figure->animate(0, 2, 1.0f / 30, PlayerDeed::Defend);
        for (s32 i = 0; i < 60 && !player.figure->animator().defending(); ++i) {
            player.figure->animate(0, 2, 1.0f / 30);
        }
        REQUIRE(player.figure->animator().defending());
        remainingHealth = 995;
        expected = PlayerDeed::Flinch;
        first = Action::HitReact;
        recovery = Action::Ready;
    }
    SECTION("stun flags reel without knocking the player off their feet") {
        blow.flags = damage::kStun;
        expected = PlayerDeed::Reel;
        first = Action::Stun;
        recovery = Action::Ready;
    }
    LevelOpponents::applyCritterBlow(blow, f.players, opponentHost, opponentHost);
    REQUIRE(player.actor.save().health() == remainingHealth);
    REQUIRE(player.reaction == expected);
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.inputs[3].attack = true;
    f.players[1].life = PlayerLife::InTower;
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.step();
    REQUIRE(player.figure->animator().action() == first);
    // The stick moves nothing until the player is up; only the knock slides the body, the
    // way the blow travelled and no further than its kick carries.
    const f32 along = blow.flags == damage::kStun ? 0.0f : blow.direction.z;
    bool gotUp = false;
    for (s32 i = 0; i < 120 && player.figure->animator().reacting(); ++i) {
        f.calls.clear();
        f.step();
        const Vec3 at = player.actor.position();
        REQUIRE(at.x == 0.0f);
        REQUIRE(at.z * along >= 0.0f);
        REQUIRE(std::abs(at.z) < 4.0f);
        if (along == 0.0f) {
            REQUIRE(at == Vec3(0));
        }
        REQUIRE_FALSE(player.figure->animator().released());
        REQUIRE(f.calls == std::vector<std::string>{"select0"});
        gotUp = gotUp || player.figure->animator().action() == recovery;
    }
    REQUIRE(gotUp);
    REQUIRE_FALSE(player.figure->animator().reacting());
    f.inputs[3].attack = false;
    // The reaction still governs the next step, leaving the stick no share of it (A50): it
    // carries the body nowhere and turns it not; the step after walks. What is left of the knock
    // is let go to see the walk alone, and the stick is pushed aside so that a turn would show.
    player.knockback.clear();
    f.inputs[3].move = MoveInput{Vec2{1, 0}, 1};
    const Vec3 settled = player.actor.position();
    const f32 facing = player.actor.yaw();
    REQUIRE(std::abs(std::remainder(facing - std::numbers::pi_v<f32> / 2,
                                    2 * std::numbers::pi_v<f32>)) > 0.1f);
    f.step();
    CHECK(player.actor.position() == settled);
    CHECK(player.actor.yaw() == facing);
    f.step();
    REQUIRE(player.actor.position().x > settled.x);
    CHECK(player.actor.yaw() == Approx(std::numbers::pi_v<f32> / 2));
}

TEST_CASE("boss capture owns the full body transform and defers throw damage until landing",
          "[game][screens][party-motion][yeti]") {
    Fixture f;
    auto& runtime = f.players[0];
    f.players[1].life = PlayerLife::InTower;
    f.inputs[3].move = MoveInput{Vec2{1, 0}, 1};
    f.inputs[3].attack = true;
    f.inputs[3].usePotion = true;
    const Mat4 hand = glm::rotate(glm::translate(Mat4{1}, Vec3{0, 10, 0}), 0.5f, Vec3{0, 0, 1});
    LevelOpponents::applyGrab({3, 0, hand, Vec3{0}, 0}, true, f.players);
    REQUIRE(runtime.capture.held());
    REQUIRE(runtime.capture.body().has_value());
    REQUIRE((*runtime.capture.body())[0] == hand[0]);
    const Vec3 heldPosition = runtime.actor.position();
    const s32 before = runtime.actor.save().health();
    f.step();
    REQUIRE(runtime.actor.position() == heldPosition);
    REQUIRE(f.calls.empty()); // walking, attacks, potions, turbo and selectors all suppressed
    // Another actor cannot steal a player or release somebody else's grip.
    LevelOpponents::applyGrab({3, 4, std::nullopt, Vec3{0, 0, 1000}, 100}, false, f.players);
    REQUIRE(runtime.capture.held());
    LevelOpponents::applyGrab({3, 0, std::nullopt, Vec3{0, -100, 1000}, 100}, true, f.players);
    REQUIRE_FALSE(runtime.capture.held());
    REQUIRE(runtime.capture.flying());
    REQUIRE(runtime.actor.save().health() == before);
    s32 impacts = 0;
    f.events.thrownImpact = [&](usize index, f32 damage) {
        REQUIRE(index == 0);
        REQUIRE(damage == 100);
        ++impacts;
    };
    f.step();
    REQUIRE(runtime.actor.position().z <= 40.0f / 30.0f);
    REQUIRE(impacts == 0);
    for (s32 frame = 0; runtime.capture.flying() && frame < 120; ++frame) {
        f.step();
    }
    REQUIRE_FALSE(runtime.capture.active());
    REQUIRE(runtime.actor.position().y == 0);
    REQUIRE(impacts == 1);
    f.step();
    REQUIRE(impacts == 1);
}

TEST_CASE("cancelled capture lowers safely and dead players do not retain attachments",
          "[game][screens][party-motion][yeti]") {
    Fixture f;
    auto& runtime = f.players[0];
    const Mat4 hand = glm::translate(Mat4{1}, Vec3{0, 8, 0});
    LevelOpponents::applyGrab({3, 0, hand, Vec3{0}, 0}, true, f.players);
    LevelOpponents::applyGrab({3, 0, std::nullopt, Vec3{0}, 0}, true, f.players);
    f.events.thrownImpact = [](usize, f32 damage) { REQUIRE(damage == 0); };
    for (s32 i = 0; runtime.capture.active() && i < 120; ++i) {
        f.step();
    }
    REQUIRE_FALSE(runtime.capture.active());
    REQUIRE(runtime.actor.position() == Vec3{0});
    LevelOpponents::applyGrab({3, 0, hand, Vec3{0}, 0}, true, f.players);
    runtime.life = PlayerLife::Dying;
    f.step();
    REQUIRE_FALSE(runtime.capture.active());
}

TEST_CASE("charge steering and strafe directions remain camera relative",
          "[game][screens][party-motion]") {
    PlayerActor actor;
    actor.spawn(0, {}, nullptr, Vec3{0}, std::numbers::pi_v<f32> / 2);
    const auto straight = PartyMotion::chargeInput(actor, {}, 0);
    REQUIRE(straight.magnitude == 1);
    REQUIRE(straight.direction.x == Approx(1));
    const MoveInput pushed{Vec2{-1, 0}, 0.25f};
    REQUIRE(PartyMotion::chargeInput(actor, pushed, 0).direction == pushed.direction);
    REQUIRE(PartyMotion::strafeWayOf(0, 0) == StrafeWay::Forward);
    REQUIRE(PartyMotion::strafeWayOf(std::numbers::pi_v<f32>, 0) == StrafeWay::Back);
    REQUIRE(PartyMotion::strafeWayOf(1.0f, 0) == StrafeWay::Right);
    REQUIRE(PartyMotion::strafeWayOf(-1.0f, 0) == StrafeWay::Left);
}

TEST_CASE("a charge looks for its target the way it rushes, or along the body under strafe",
          "[game][party-motion][charge]") {
    // In a charge PlayerMotion heads the stick's way when it is pushed past a quarter
    // (lbl_80347B58), else move_yaw (pmotion.c 971-977, 1003-1005), but move_yaw while strafe is
    // held with the stick pushed (fn_80088938's 9 to 12, 999-1002); its one PlayerGetTarget a
    // frame looks along that heading (1565-1570).
    const auto root = test::turboAssets();
    writeTextFile(root / "PLAYERS/WAR/ANIM/animations.json", R"({"trees":[{"name":"WAR",
      "nodes":[{"name":"BODY","parent":-1,"position":[0,0,0]}],"sequences":[
      {"name":"READY","frames":60,"rate":30},
      {"name":"SHOVE","frames":60,"rate":30}]}]})");
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    player.turbo.add(100);
    f.inputs[3].chargePressed = true;
    f.step();
    f.inputs[3].chargePressed = false;
    REQUIRE(player.figure->animator().shoving());
    // A stick pushed under a quarter steers nothing: the rush and its look go straight on.
    f.inputs[3].move = MoveInput{Vec2{1, 0}, 0.2f};
    f.step();
    REQUIRE(player.figure->animator().shoving());
    REQUIRE(player.meleeFacing);
    CHECK(player.meleeFacing->x == Approx(0.0f).margin(1e-6f));
    CHECK(player.meleeFacing->z == Approx(1.0f));
    // Past a quarter the stick turns both.
    f.inputs[3].move = MoveInput{Vec2{1, 0}, 1.0f};
    f.step();
    REQUIRE(player.figure->animator().shoving());
    REQUIRE(player.meleeFacing);
    CHECK(player.meleeFacing->x == Approx(1.0f));
    CHECK(player.meleeFacing->z == Approx(0.0f).margin(1e-6f));
    REQUIRE(player.actor.facing().x == Approx(1.0f));
    // With strafe held the look stays where the body faced as the frame began, the stick
    // pushed elsewhere or not.
    f.inputs[3].strafe = true;
    for (const Vec2 stick : {Vec2{0, 1}, Vec2{-1, 0}}) {
        CAPTURE(stick.x, stick.y);
        const Vec3 facing = player.actor.facing();
        f.inputs[3].move = MoveInput{stick, 1.0f};
        f.step();
        REQUIRE(player.figure->animator().shoving());
        REQUIRE(player.meleeFacing);
        CHECK(player.meleeFacing->x == Approx(facing.x).margin(1e-6f));
        CHECK(player.meleeFacing->z == Approx(facing.z).margin(1e-6f));
    }
}

TEST_CASE("held close attack input advances slowly and dispatches melee contacts instead of throws",
          "[game][screens][party-motion][melee][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    Fixture f;
    test::FakeRenderDevice device;
    f.players[0].figure =
        PlayerFigure::load(device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    s32 contacts = 0;
    s32 missiles = 0;
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.attackDeed = [](usize, bool strong, bool, const Vec3&) {
        return strong ? PlayerDeed::MeleeSlow : PlayerDeed::Melee;
    };
    f.events.perform = [&](usize, PartyMotion::Action action) {
        contacts += action == PartyMotion::Action::Melee ? 1 : 0;
        missiles +=
            action == PartyMotion::Action::ThrowWeapon || action == PartyMotion::Action::StrongThrow
                ? 1
                : 0;
    };
    f.inputs[3].attack = true;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    for (s32 frame = 0; frame < 60; ++frame) {
        const Vec3 before = f.players[0].actor.position();
        f.step();
        CHECK(f.players[0].actor.position().z > before.z);
        CHECK(f.players[0].actor.position().x == 0);
    }
    CHECK(contacts >= 3);
    CHECK(missiles == 0);
    CHECK(f.players[0].figure->animator().meleeing());
}

TEST_CASE("a knock turns its victim at once and slides it from the next frame",
          "[game][screens][party-motion][knockback]") {
    Fixture f;
    f.players[0].knockback.queue(Vec3{1, 0, 0}, Knockback::kKnockDown, 10.0f);
    f.step();
    CHECK(f.players[0].actor.yaw() == Approx(std::numbers::pi_v<f32> / 2));
    CHECK(f.players[0].actor.position().x == Approx(0.0f));
    f.step();
    CHECK(f.players[0].actor.position().x == Approx(32.0f / 30.0f));
    for (s32 frame = 0; frame < 30; ++frame) {
        f.step();
    }
    const f32 rest = f.players[0].actor.position().x;
    CHECK(rest < 4.0f);
    f.step();
    CHECK(f.players[0].actor.position().x == Approx(rest)); // the slide is over
    // The fallen are not pushed.
    f.players[1].life = PlayerLife::InTower;
    f.players[1].knockback.queue(Vec3{1, 0, 0}, Knockback::kKnockDown, 10.0f);
    f.step();
    f.step();
    CHECK(f.players[1].actor.position().x == Approx(10.0f));
}

/** How far member 0 of `f` goes in one step. */
Vec3 steppedBy(Fixture& f) {
    const Vec3 from = f.players[0].actor.position();
    f.step();
    return f.players[0].actor.position() - from;
}

TEST_CASE("a step's knock, shove and walk go together, held along each axis to one and a half "
          "times the pace, or forty a second the frame after a heavy kick",
          "[game][screens][party-motion][knockback][move-limit]") {
    const auto knockedBy = [](Fixture& f, const Vec3& push, u32 flags) {
        f.players[0].knockback.queue(push, flags, 10.0f);
        f.step(); // the kick, which only turns the body
        f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    };
    SECTION("a knock along the walk takes the walk into its limit") {
        Fixture f;
        const f32 limit = Knockback::kPaceLimit * f.players[0].actor.speed() / 30.0f;
        knockedBy(f, Vec3{0, 0, 1}, Knockback::kKnockBack); // sixteen a second, and five walked
        const Vec3 moved = steppedBy(f);
        CHECK(moved.z == Approx(limit));
        CHECK(moved.x == Approx(0.0f).margin(1.0e-6f));
        // A shove goes into the same limit.
        f.players[0].knockback.shove(Vec3{0, 0, 1}, 1.0f / 30.0f);
        CHECK(steppedBy(f).z == Approx(limit));
    }
    SECTION("a knock across the walk is held apart from it, an axis at a time") {
        Fixture f;
        const f32 pace = f.players[0].actor.speed();
        knockedBy(f, Vec3{1, 0, 0}, Knockback::kKnockBack);
        const Vec3 moved = steppedBy(f);
        CHECK(moved.x == Approx(Knockback::kPaceLimit * pace / 30.0f));
        CHECK(moved.z == Approx(pace / 30.0f));
    }
    SECTION("a knock back against the walk stops the walk while it carries the body") {
        Fixture f;
        const f32 limit = Knockback::kPaceLimit * f.players[0].actor.speed() / 30.0f;
        knockedBy(f, Vec3{0, 0, -1}, Knockback::kKnockBack);
        CHECK(steppedBy(f).z == Approx(-limit)); // sixteen back, nothing of the walk forward
        CHECK(f.players[0].actor.yaw() == Approx(0.0f)); // turned to the stick all the same
        // Once the slide has died to under a twentieth of a unit a frame, the walk goes again.
        for (s32 frame = 0;
             frame < 30 && Knockback::opposes(f.players[0].knockback.velocity(), 0.0f); ++frame) {
            f.step();
        }
        REQUIRE_FALSE(Knockback::opposes(f.players[0].knockback.velocity(), 0.0f));
        CHECK(steppedBy(f).z > 0.0f);
    }
    SECTION("the frame after a heavy kick goes up to forty a second, walk and all") {
        Fixture f;
        const f32 limit = Knockback::kPaceLimit * f.players[0].actor.speed() / 30.0f;
        knockedBy(f, Vec3{0, 0, 1}, Knockback::kBlownAway); // a hundred a second, and five walked
        CHECK(steppedBy(f).z == Approx(Knockback::kFastLimit / 30.0f));
        CHECK(steppedBy(f).z == Approx(limit));
    }
    SECTION("a rise lifts the body no higher than the limit, and the floor takes it back") {
        Fixture f;
        const f32 limit = Knockback::kPaceLimit * f.players[0].actor.speed() / 30.0f;
        f.players[0].knockback.addVelocity(Vec3{0, 30, 0});
        f.step();
        CHECK(f.players[0].actor.position().y == Approx(limit));
        for (s32 frame = 0; frame < 30; ++frame) {
            f.step();
            CHECK(f.players[0].actor.position().y <= limit + 1.0e-5f);
        }
        CHECK(f.players[0].actor.position().y == Approx(0.0f).margin(1.0e-5f));
        // Nothing presses it down.
        f.players[0].knockback.addVelocity(Vec3{0, -30, 0});
        f.step();
        CHECK(f.players[0].actor.position().y == 0.0f);
    }
}

TEST_CASE("a falling push stops a walk against it and leaves the body's height alone",
          "[game][screens][party-motion][knockback][move-limit]") {
    // A blow from above keeps its fall in the slide, and the walk-stop test measures all of it
    // (pmotion.c 1021-1031), but the step never goes down for it (1059-1061).
    Fixture f;
    // Along the ground alone the knock, 0.8 a second back, is too slow to stop a walk.
    f.players[0].knockback.queue(Vec3{0, -1, -0.05f}, Knockback::kKnockBack, 10.0f);
    f.step(); // the kick, which only turns the body
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    s32 held = 0;
    while (held < 30 && Knockback::opposes(f.players[0].knockback.velocity(), 0.0f)) {
        CAPTURE(held);
        const f32 back = f.players[0].knockback.velocity().z / 30.0f;
        CHECK(steppedBy(f).z == Approx(back)); // the slide alone, nothing of the walk
        CHECK(f.players[0].actor.position().y == 0.0f);
        ++held;
    }
    CHECK(held > 1);
    // Once the slide has slowed the walk goes on, the body still on the ground.
    CHECK(steppedBy(f).z > 0.0f);
    CHECK(f.players[0].actor.position().y == 0.0f);
}

TEST_CASE("a body in a turbo move goes by its walk alone: a push or a shove carries it nowhere, "
          "though the slide dies away all the same",
          "[game][screens][party-motion][knockback][assets]") {
    // PlayerMotion leaves the knock and the shove out of a body in attack category 11 or 12
    // (0x80081860-0x80081888) and decays the knock a frame regardless (0x80082914).
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    constexpr f32 kPush = 30.0f;               ///< a great one's contact, units a second
    constexpr f32 kNativeFrame = 1.0f / 30.0f; ///< the fixture's step
    const auto stepped = [&](bool turbo) {
        Fixture f;
        f.players[1].life = PlayerLife::InTower;
        PlayerRuntime& player = f.players[0];
        player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        player.floor.object = 0;
        f.events.advanceTurbo = [](usize, s32, f32) {};
        f.events.perform = [](usize, PartyMotion::Action) {};
        if (turbo) {
            player.figure->animate(0, 2, kNativeFrame, PlayerDeed::TurboStrong);
        }
        REQUIRE(player.figure->animator().planted() == turbo);
        player.knockback.addVelocity(Vec3{kPush, 0, 0});
        player.knockback.shove(Vec3{0, 0, 1}, kNativeFrame);
        const Vec3 before = player.actor.position();
        f.step();
        CHECK(player.figure->animator().planted() == turbo);
        CHECK(player.knockback.velocity().x == Approx(kPush * Knockback::kDecay));
        return player.actor.position() - before;
    };
    const Vec3 standing = stepped(false);
    CHECK(standing.x > 0.1f);
    CHECK(standing.z > 0.01f);
    const Vec3 turbo = stepped(true);
    CHECK(turbo.x == Approx(0.0f).margin(1.0e-6f));
    CHECK(turbo.z == Approx(0.0f).margin(1.0e-6f));
}

TEST_CASE("a held member walks nowhere, turns to its point at the native rate, still slides, "
          "and walks again when let go",
          "[game][screens][party-motion][legend][rite-hold]") {
    Fixture f;
    f.events.restraint = [](usize i) {
        return i == 0 ? PartyMotion::Restraint{.faceToward = Vec3{0, 0, -10}}
                      : PartyMotion::Restraint{};
    };
    f.players[0].actor.turnTo(std::numbers::pi_v<f32> / 2); // facing +x, the point behind it
    f.inputs[3].move = MoveInput{Vec2{1, 0}, 1};            // pushing on along +x
    // Nine hundred degrees a second at the stance's full turn: a sixth of a turn a frame.
    constexpr f32 kFrameTurn = 5.0f * std::numbers::pi_v<f32> / 30.0f;
    f.step();
    CHECK(f.players[0].actor.position() == Vec3{0});
    CHECK(f.players[0].actor.yaw() == Approx(std::numbers::pi_v<f32> / 2 + kFrameTurn));
    for (s32 frame = 0; frame < 6; ++frame) {
        f.step();
    }
    CHECK(f.players[0].actor.position() == Vec3{0});
    CHECK(std::abs(std::remainder(f.players[0].actor.yaw() - std::numbers::pi_v<f32>,
                                  2.0f * std::numbers::pi_v<f32>)) == Approx(0.0f).margin(1.0e-5f));
    // The other member, held to nothing, walks the same stick's way.
    f.inputs[1].move = MoveInput{Vec2{1, 0}, 1};
    const f32 otherX = f.players[1].actor.position().x;
    f.step();
    CHECK(f.players[1].actor.position().x > otherX);
    // A knock still slides it.
    f.players[0].knockback.queue(Vec3{1, 0, 0}, Knockback::kKnockBack, 10.0f);
    f.step();
    f.step();
    CHECK(f.players[0].actor.position().x > 0.1f);
    CHECK(f.players[0].actor.position().z == Approx(0.0f).margin(1.0e-5f));
    // Let go, it walks the stick's way again.
    f.events.restraint = {};
    f.players[0].knockback.clear();
    const Vec3 from = f.players[0].actor.position();
    f.step();
    CHECK(f.players[0].actor.position().x - from.x == Approx(f.players[0].actor.speed() / 30.0f));
}

TEST_CASE("a held member aiming with the cursor turns to its point at the native rate all the "
          "same, and to the cursor again when let go",
          "[game][screens][party-motion][legend][rite-hold][cursor]") {
    // State 2 sets every player's heading to the boss (0x800816c4-0x80081720); the cursor's
    // facing gives way to it as the stick's does.
    Fixture f;
    f.events.restraint = [](usize i) {
        return i == 0 ? PartyMotion::Restraint{.faceToward = Vec3{0, 0, -10}}
                      : PartyMotion::Restraint{};
    };
    f.players[0].actor.turnTo(std::numbers::pi_v<f32> / 2); // facing +x, the point behind it
    f.inputs[3].aimDirection = Vec3{1, 0, 0};               // the cursor off along +x
    constexpr f32 kFrameTurn = 5.0f * std::numbers::pi_v<f32> / 30.0f;
    f.step();
    CHECK(f.players[0].actor.yaw() == Approx(std::numbers::pi_v<f32> / 2 + kFrameTurn));
    for (s32 frame = 0; frame < 6; ++frame) {
        f.step();
    }
    CHECK(std::abs(std::remainder(f.players[0].actor.yaw() - std::numbers::pi_v<f32>,
                                  2.0f * std::numbers::pi_v<f32>)) == Approx(0.0f).margin(1.0e-5f));
    CHECK(f.players[0].actor.position() == Vec3{0});
    f.events.restraint = {};
    f.step();
    CHECK(f.players[0].actor.yaw() == Approx(std::numbers::pi_v<f32> / 2));
}

TEST_CASE("a restraint's pace holds every step along each axis, a heavy kick's free frame too",
          "[game][screens][party-motion][legend][move-limit]") {
    Fixture f;
    static constexpr f32 kCrawl = 2.0f; // static: the restraint's optional binds it
    f.events.restraint = [](usize) { return PartyMotion::Restraint{.axisPace = kCrawl}; };
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    CHECK(steppedBy(f).z == Approx(kCrawl / 30.0f));
    // Diagonally each axis is held, not the whole.
    f.inputs[3].move = MoveInput{glm::normalize(Vec2{1, 1}), 1};
    const Vec3 diagonal = steppedBy(f);
    CHECK(diagonal.x == Approx(kCrawl / 30.0f));
    CHECK(diagonal.z == Approx(kCrawl / 30.0f));
    // A blow that would send it forty a second is held to the crawl as well.
    f.inputs[3].move = {};
    f.players[0].knockback.queue(Vec3{0, 0, 1}, Knockback::kBlownAway, 10.0f);
    f.step();
    CHECK(steppedBy(f).z == Approx(kCrawl / 30.0f));
    // At sixty a second the crawl is the same a second.
    Fixture fine;
    fine.events.restraint = f.events.restraint;
    fine.events.select = [](usize, const SelectorInput&, s32) {}; // a tick at a time
    fine.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    for (s32 tick = 0; tick < 60; ++tick) {
        PartyMotion::step(fine.players, fine.inputs, false, 0, 1, 1.0f / 60.0f, fine.collision,
                          fine.level);
    }
    CHECK(fine.players[0].actor.position().z == Approx(kCrawl));
}

TEST_CASE("a potion's gesture leaves the stick no share of the steps it governs",
          "[game][party-motion][potion][assets]") {
    // DoPlayerAction stores A50 = 0 for the potions' rows, past P_LAST_ATTACK
    // (0x800ADAEC-0x800ADB08), keyed on the action its call began in, and PlayerMotion takes the
    // stick by the A50 the call before left (0x800816C0): from the second update after a potion
    // is asked until the one after its gesture ends, the stick neither moves nor turns the body.
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.actor.save().progress().inventory.addPotions(1, 1);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    f.inputs[3].usePotion = true;
    f.step();
    REQUIRE(player.figure->animator().conjuring());
    f.inputs[3].usePotion = false;
    // The update after the press is still the stance's, which the stick steers.
    f.inputs[3].move = MoveInput{Vec2{1, 0}, 1};
    const Vec3 pressed = player.actor.position();
    f.step();
    REQUIRE(player.figure->animator().conjuring());
    CHECK(player.actor.position().x > pressed.x);
    CHECK(player.actor.yaw() == Approx(std::numbers::pi_v<f32> / 2));
    // From the next on the gesture governs: pushed back the other way, the stick goes nowhere.
    f.inputs[3].move = MoveInput{Vec2{-1, 0}, 1};
    const Vec3 at = player.actor.position();
    const f32 yaw = player.actor.yaw();
    s32 governed = 0;
    for (; player.figure->animator().conjuring() && governed < 120; ++governed) {
        f.step();
        CHECK(player.actor.position() == at);
        CHECK(player.actor.yaw() == yaw);
    }
    REQUIRE(governed > 0);
    REQUIRE(governed < 120);
    // The gesture's end governs one step more; the one after goes the stick's way.
    f.step();
    CHECK(player.actor.position() == at);
    CHECK(player.actor.yaw() == yaw);
    f.step();
    CHECK(player.actor.position().x < at.x);
    CHECK(player.actor.yaw() == Approx(-std::numbers::pi_v<f32> / 2));
}

TEST_CASE("a barred potion's gesture plays out, but nothing goes off at its release",
          "[game][screens][party-motion][legend][potion][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    const auto released = [&](bool barred, bool PlayInput::*button) {
        Fixture f;
        f.players[0].figure =
            PlayerFigure::load(device, root, f.players[0].actor.save(), Entrance::Skip);
        REQUIRE(f.players[0].figure);
        f.players[0].floor.object = 0;
        f.players[0].actor.save().progress().inventory.addPotions(1, 1);
        std::vector<PartyMotion::Action> actions;
        f.events.advanceTurbo = [](usize, s32, f32) {};
        f.events.perform = [&actions](usize i, PartyMotion::Action action) {
            if (i == 0) {
                actions.push_back(action);
            }
        };
        f.events.restraint = [barred](usize) {
            return PartyMotion::Restraint{.potionsBarred = barred};
        };
        f.inputs[3].*button = true;
        bool gestured = false;
        for (s32 frame = 0; frame < 90; ++frame) {
            f.step();
            gestured = gestured || f.players[0].figure->animator().conjuring();
            f.inputs[3].*button = false;
        }
        CHECK(gestured);
        return actions;
    };
    for (const auto [button, cast] :
         {std::pair{&PlayInput::usePotion, PartyMotion::Action::UsePotion},
          std::pair{&PlayInput::throwPotion, PartyMotion::Action::ThrowPotion},
          std::pair{&PlayInput::shieldPotion, PartyMotion::Action::ShieldPotion}}) {
        CAPTURE(static_cast<s32>(cast));
        CHECK(std::ranges::count(released(false, button), cast) == 1);
        CHECK(std::ranges::count(released(true, button), cast) == 0);
    }
}

TEST_CASE("a combo's pinball and charger keep their own pace through a restraint",
          "[game][screens][party-motion][legend][combo][move-limit]") {
    const PartyMotion::Restraint held{.faceToward = Vec3{0, 0, -50}, .axisPace = 2.0f};
    SECTION("the warrior's pinball flies on at thirty a second (anim 0x89 has no clamp)") {
        Fixture f;
        f.events.restraint = [&held](usize) { return held; };
        PartyCombo::begin(f.players, 0, 1);
        f.players[1].combo.role = ComboRole::Thrown;
        f.players[1].actor.turnTo(0.0f);
        const f32 z = f.players[1].actor.position().z;
        f.step();
        CHECK(f.players[1].actor.position().z == Approx(z + ComboMove::kFlightSpeed / 30.0f));
    }
    SECTION("the dwarf's charger runs at its ride's pace (motion 0x1d has no clamp)") {
        Fixture f;
        f.events.restraint = [&held](usize) { return held; };
        PartyCombo::begin(f.players, 0, 1);
        f.players[0].combo.grabberClass = ComboMove::kDwarf;
        f.players[1].combo.grabberClass = ComboMove::kDwarf;
        f.players[1].combo.role = ComboRole::Thrown;
        f.players[1].actor.turnTo(0.0f);
        f.inputs[3].move = MoveInput{Vec2{0, 1}, 1}; // the dwarf's stick steers
        const f32 z = f.players[1].actor.position().z;
        const f32 pace = f.players[1].actor.speed();
        f.step();
        CHECK(f.players[1].actor.position().z == Approx(z + pace * ComboMove::kRidePace / 30.0f));
    }
}

TEST_CASE("a body lost under the world stands again beside another, or at the start",
          "[game][screens][party-motion][falling]") {
    Fixture f;
    // Held above its floor, it sinks at sixteen a second.
    f.players[0].actor.place(Vec3{0, 2, 0});
    f.step();
    CHECK(f.players[0].actor.position().y == Approx(2.0f - 16.0f / 30.0f));
    // Out past the floor's edge, lost under it: stood again round the other player, on the
    // first of the original's spots, two spread steps back on each axis (0x80120C30).
    f.players[1].actor.place(Vec3{500, -10, 0});
    f.players[0].actor.place(Vec3{0, 0, 0});
    f.step();
    const Vec3 rescued = f.players[1].actor.position();
    const f32 unit = PartyMotion::kSpreadMargin + f.players[0].actor.reach();
    CHECK(rescued.y == 0.0f);
    CHECK(rescued.x == Approx(-2 * unit));
    CHECK(rescued.z == Approx(-2 * unit));
    // With nobody to stand beside, the level's start.
    f.players[0].life = PlayerLife::InTower;
    f.players[1].actor.place(Vec3{500, -10, 0});
    f.events.startPoint = [] { return std::optional<Vec3>{Vec3{7, 0, 7}}; };
    f.step();
    CHECK(f.players[1].actor.position() == Vec3{7, 0, 7});
    CHECK_FALSE(PartyMotion::rescueSpot(f.players, 1, f.collision).has_value());
}
TEST_CASE("a lost body is not stood again within another member's width, but on the next spot",
          "[game][screens][party-motion][falling][party-spacing]") {
    // try_location refuses a spot inside another member (PlayerCollidePlayers at col_radius,
    // pmotion.c 803), and get_player_pos tries the next of its sixteen (pmotion.c 611-625).
    const Fixture f;
    std::array<PlayerRuntime, 3> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0}, 0);
    players[1].actor.spawn(1, {}, nullptr, Vec3{500, -10, 0}, 0);
    const f32 unit = PartyMotion::kSpreadMargin + players[0].actor.reach();
    players[2].actor.spawn(2, {}, nullptr, Vec3{-2 * unit, 0, -2 * unit}, 0);
    const auto spot = PartyMotion::rescueSpot(players, 1, f.collision);
    REQUIRE(spot.has_value());
    CHECK(spot->x == Approx(-2 * unit));
    CHECK(spot->z == Approx(0.0f).margin(1e-5f));
    CHECK(glm::distance(*spot, players[2].actor.position()) >
          players[1].actor.reach() + players[2].actor.reach());
}

TEST_CASE("a party put down side by side stands still on its first update, nobody within "
          "another's widths",
          "[game][party-motion][party-collision][party-spacing]") {
    // The original sets its players two spread steps apart at the round's start (the spread at
    // 0x80120C10 times 0.5 + col_radius, pmotion.c 549-563), outside the whole widths the
    // members keep between them (pmotion.c 1155-1157).
    const Fixture f;
    std::array<PlayerRuntime, 4> players;
    for (usize i = 0; i < players.size(); ++i) {
        players[i].actor.spawn(static_cast<s32>(i), {}, nullptr,
                               Vec3{static_cast<f32>(i) * PartyMotion::kStartSpacing, 0, 0}, 0);
    }
    REQUIRE(PartyMotion::kStartSpacing > players[0].actor.reach() + players[1].actor.reach());
    test::ScriptedMotion level;
    const std::array<PlayInput, 4> still{};
    PartyMotion::step(players, still, true, 0, 2, 1.0f / 30.0f, f.collision, level);
    for (usize i = 0; i < players.size(); ++i) {
        CAPTURE(i);
        CHECK(players[i].actor.position() ==
              Vec3{static_cast<f32>(i) * PartyMotion::kStartSpacing, 0, 0});
        CHECK(players[i].knockback == Knockback{});
    }
}

TEST_CASE("it passes to a player touched once it has been held a second, and not past a fall",
          "[game][screens][party-motion][it]") {
    Fixture f;
    std::vector<usize> tagged;
    f.events.perform = [&](usize i, PartyMotion::Action action) {
        if (action == PartyMotion::Action::Tagged) {
            tagged.push_back(i);
        }
    };
    f.players[0].itTicks = 1;
    f.players[1].actor.place(Vec3{0.5f, 0.0f, 0.0f});
    std::array<std::optional<usize>, 2> contacts{1, std::nullopt};
    PartyMotion::passIt(f.players, 2, f.level, contacts);
    CHECK(tagged.empty()); // held too short a while to pass on
    CHECK(f.players[0].itTicks == 3);
    f.players[0].itTicks = PartyMotion::kItHold + 1;
    PartyMotion::passIt(f.players, 2, f.level, contacts);
    CHECK(tagged == std::vector<usize>{1});
    CHECK(f.players[0].itTicks == 0);
    CHECK(f.players[1].itTicks == 3);
    // Apart, it stays where it is.
    f.players[1].actor.place(Vec3{10.0f, 0.0f, 0.0f});
    f.players[1].itTicks = 100;
    contacts = {};
    PartyMotion::passIt(f.players, 2, f.level, contacts);
    CHECK(tagged.size() == 1);
    CHECK(f.players[1].itTicks == 102);
    // The fallen are it no more.
    f.players[1].life = PlayerLife::InTower;
    PartyMotion::passIt(f.players, 2, f.level, contacts);
    CHECK(f.players[1].itTicks == 0);
}

TEST_CASE("it transfers on the resolved body contact even when the recipient is pushed away",
          "[game][screens][party-motion][it]") {
    // PlayerMotion passes IT in its PlayerCollidePlayers branch (0x80081504),
    // before the recipient takes its own step; a post-step overlap is not required.
    Fixture f;
    std::vector<usize> tagged;
    f.events.perform = [&](usize i, PartyMotion::Action action) {
        if (action == PartyMotion::Action::Tagged) {
            tagged.push_back(i);
        }
    };
    const f32 reach = f.players[0].actor.reach() + f.players[1].actor.reach();
    f.players[1].actor.place(Vec3{0, 0, reach + 0.1f});
    f.players[0].itTicks = PartyMotion::kItHold + 1;
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.step();
    CHECK(tagged == std::vector<usize>{1});
    CHECK(f.players[0].itTicks == 0);
    CHECK(f.players[1].itTicks > 0);
    CHECK(glm::distance(f.players[0].actor.position(), f.players[1].actor.position()) >= reach);
    f.step();
    CHECK(tagged.size() == 1);
}

TEST_CASE("a gassed body standing still still has its buttons read; a pickup's gesture waits for "
          "nothing else to be asked",
          "[game][screens][party-motion][pickup]") {
    Fixture f;
    std::vector<std::string> log;
    f.events = orderLog(log);
    f.players[0].gagSeconds = 0.5f;
    f.inputs[3].attack = true;
    f.step();
    // PlayerMotion retches only on fn_80088938's stand: the attack is asked for as ever, and
    // the HUD selector stepped.
    CHECK(std::ranges::find(log, "attackDeed0") != log.end());
    CHECK(std::ranges::find(log, "select0") != log.end());
    CHECK(f.players[0].gagSeconds == Approx(0.5f - 1.0f / 30.0f));
    f.inputs[3] = {};
    f.players[0].gagSeconds = 0.0f;
    f.players[0].gesture = PlayerDeed::Pick;
    f.players[0].reaction = PlayerDeed::Flinch;
    f.step();
    CHECK(f.players[0].gesture == PlayerDeed::Pick); // kept while something else is asked
    f.step();
    CHECK(f.players[0].gesture == PlayerDeed::None);
}

TEST_CASE("a halo wearer holding Death stands facing him but can still toggle inventory",
          "[game][screens][party-motion][death]") {
    Fixture f;
    std::vector<bool> allowed;
    f.events.deathContact = [](usize i, f32) -> std::optional<Vec3> {
        return i == 0 ? std::optional{Vec3{10, 0, 0}} : std::nullopt;
    };
    f.events.grabDeath = [&](usize i, s32, bool may, f32) -> std::optional<Vec3> {
        if (i != 0) {
            return std::nullopt;
        }
        allowed.push_back(may);
        return may ? std::optional{Vec3{10, 0, 0}} : std::nullopt;
    };
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.inputs[3].attack = true;
    f.step();
    CHECK(f.players[0].actor.position() == Vec3{0, 0, 0});                  // no step taken
    CHECK(f.players[0].actor.yaw() == Approx(std::numbers::pi_v<f32> / 2)); // facing him
    CHECK(std::ranges::find(f.calls, "select0") != f.calls.end());
    f.step(true);
    CHECK(allowed == std::vector<bool>{true, false}); // held, no hold may be made
}

TEST_CASE("Death contact is queried before input and drained only after movement is resolved",
          "[game][screens][party-motion][death]") {
    Fixture f;
    f.inputs[3].move = {{0, 1}, 1};
    s32 drains = 0;
    f.events.deathContact = [&](usize i, f32) -> std::optional<Vec3> {
        if (i == 0) {
            CHECK(drains == 0);
            CHECK(f.players[i].actor.position() == Vec3{0});
        }
        return std::nullopt;
    };
    f.events.resolveMovement = [](usize i, const Vec3&, const Vec3& to, bool) -> CreatureStep {
        return {i == 0 ? Vec3{0, 0, 0.1f} : to};
    };
    f.events.grabDeath = [&](usize i, s32 ticks, bool allowed, f32) -> std::optional<Vec3> {
        if (i == 0) {
            ++drains;
            CHECK(ticks == 2);
            CHECK(allowed);
            CHECK(f.players[i].actor.position() == Vec3{0, 0, 0.1f});
            return Vec3{1, 0, 1};
        }
        return std::nullopt;
    };
    f.step();
    CHECK(drains == 1);
    CHECK(f.players[0].actor.yaw() == Approx(std::atan2(1.0f, 0.9f)));
}

TEST_CASE("Death's contact and hold are judged against the yaw the body had as its step began",
          "[game][party-motion][death]") {
    // PlayerMotion's halo test measures melee_yaw from the yaw read as the frame begins
    // (0x800815F4), not from where the walk has turned the body by the time it holds.
    Fixture f;
    f.inputs[3].move = {{1, 0}, 1}; // the stick turns the walk a quarter
    std::vector<f32> contactYaws;
    std::vector<f32> grabYaws;
    std::vector<f32> bodyYaws; // the body's own as each hold is asked for
    f.events.deathContact = [&](usize i, f32 startYaw) -> std::optional<Vec3> {
        if (i == 0) {
            contactYaws.push_back(startYaw);
        }
        return std::nullopt;
    };
    f.events.grabDeath = [&](usize i, s32, bool, f32 startYaw) -> std::optional<Vec3> {
        if (i == 0) {
            grabYaws.push_back(startYaw);
            bodyYaws.push_back(f.players[0].actor.yaw());
        }
        return std::nullopt;
    };
    f.step();
    f.step();
    REQUIRE(bodyYaws.size() == 2);
    REQUIRE(std::abs(bodyYaws[0]) > 1.0f); // the first step has turned it
    CHECK(contactYaws == std::vector<f32>{0.0f, bodyYaws[0]});
    CHECK(grabYaws == std::vector<f32>{0.0f, bodyYaws[0]});
}

TEST_CASE("a halo wearer a capture or a partner's combo takes aside lets go of the Death it held",
          "[game][party-motion][death][death-hold]") {
    // The swarm holds Death still for a hold this update's step made, so a body that makes no
    // step this update holds him no longer.
    Fixture f;
    constexpr s32 kDeath = 4;
    f.players[0].deathHeld = kDeath;
    std::vector<bool> asked; // whether each of member 0's grabs might hold
    f.events.grabDeath = [&](usize i, s32, bool allowed, f32) -> std::optional<Vec3> {
        if (i == 0) {
            asked.push_back(allowed);
            f.players[0].deathHeld = -1;
        }
        return std::nullopt;
    };
    SECTION("captured") {
        const Mat4 hand = glm::translate(Mat4{1}, Vec3{0, 10, 0});
        LevelOpponents::applyGrab({3, 0, hand, Vec3{0}, 0}, true, f.players);
        REQUIRE(f.players[0].capture.active());
    }
    SECTION("flung by a partner's combo") {
        f.events.advanceTurbo = [](usize, s32, f32) {};
        PartyCombo::begin(f.players, 1, 0);
        f.players[0].combo.grabberClass = ComboMove::kWarrior;
        f.players[0].combo.role = ComboRole::Thrown;
        f.players[0].combo.ticksLeft = ComboMove::kFlightTicks;
        REQUIRE(PartyCombo::aside(f.players[0]));
    }
    f.step();
    CHECK(asked == std::vector<bool>{false});
    CHECK(f.players[0].deathHeld == -1);
    // Holding nothing, it asks nothing.
    f.step();
    CHECK(asked.size() == 1);
}

TEST_CASE("a member walking into another is stopped and shoves them along",
          "[game][screens][party-motion][party-collision]") {
    Fixture f;
    f.players[1].actor.place(Vec3{0, 0, 3});
    const f32 reach = f.players[0].actor.reach() + f.players[1].actor.reach();
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    for (s32 i = 0; i < 30; ++i) {
        f.step();
        const f32 apart =
            glm::distance(f.players[0].actor.position(), f.players[1].actor.position());
        CHECK(apart >= reach - 0.01f);
    }
    // It yields to the shoves, slowly, and knows it is pushed.
    CHECK(f.players[1].actor.position().z > 3.0f);
    CHECK(f.players[1].actor.position().z < 3.0f + 30.0f * f.players[1].actor.speed() / 30.0f);
    CHECK(f.players[1].knockback.pushed());
    CHECK_FALSE(f.players[0].knockback.pushed());
    // Let go of, the shove fades.
    f.inputs[3].move = MoveInput{};
    for (s32 i = 0; i < 30; ++i) {
        f.step();
    }
    CHECK_FALSE(f.players[1].knockback.pushed());
    CHECK_FALSE(f.players[1].knockback.sliding());
}

/** The fixture's step, a 30 Hz frame. */
constexpr f32 kMotionFrame = 1.0f / 30.0f;
/** How far a barrel ahead lets the walker's step go in the shove tests. */
constexpr f32 kBarrelLeaves = 0.1f;

/** The walk the fixture's first player makes in a step with the stick full ahead, as its
 * update takes it. */
f32 strideOf(const PlayerActor& walker) {
    return walker.speed() * kMotionFrame;
}

/** The knock of a member standing still once another's step has shoved it by `displacement`
 * and its own step of the frame has gone by, as the fixture's step leaves it. */
Knockback shovedBy(const Vec3& displacement, const PlayerActor& body) {
    Knockback knock;
    knock.shove(displacement, kMotionFrame);
    (void)knock.step(kMotionFrame, body.speed());
    (void)knock.kick(body.yaw(), false);
    knock.endFrame();
    return knock;
}

/** Stands the fixture's second player half a stride beyond where the first, walking ahead
 * along +z, would touch it, and sets the first walking. */
void standInTheWay(Fixture& f) {
    const f32 apart = f.players[0].actor.reach() + f.players[1].actor.reach();
    f.players[1].actor.place(Vec3{0, 0, apart + 0.5f * strideOf(f.players[0].actor)});
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
}

TEST_CASE("a step stopped dead at a creature still shoves the member it ran into, by the step as "
          "meant",
          "[game][party-motion][party-collision][motion-order]") {
    // PlayerCollidePlayers meets the walk before walls, floors and creatures (pmotion.c
    // 1152-1175; PlayerCollideItems comes after, 0x800826A0): Auto Attack's stop takes back the
    // walker's step, not the shove it gave.
    Fixture f;
    standInTheWay(f);
    f.events.resolveMovement = [](usize i, const Vec3& from, const Vec3& to, bool) -> CreatureStep {
        return {i == 0 ? Vec3{from.x, to.y, from.z} : to};
    };
    f.step();
    CHECK(f.players[0].actor.position() == Vec3{0});
    CHECK(f.players[1].knockback.pushed());
    CHECK(f.players[1].knockback ==
          shovedBy(Vec3{0, 0, strideOf(f.players[0].actor)}, f.players[1].actor));
}

TEST_CASE("what the creatures make of a step does not bend the shove",
          "[game][party-motion][party-collision][motion-order]") {
    Fixture f;
    // Close enough that the step as the creature pass turns it still meets the member.
    const f32 apart = f.players[0].actor.reach() + f.players[1].actor.reach();
    f.players[1].actor.place(Vec3{0, 0, apart + 0.02f});
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    // The scripted creature pass halves the step and turns it a twelfth of a turn.
    f.events.resolveMovement = [](usize i, const Vec3& from, const Vec3& to, bool) -> CreatureStep {
        if (i != 0) {
            return {to};
        }
        const f32 turn = std::numbers::pi_v<f32> / 6.0f;
        const Vec3 step = to - from;
        return {from + 0.5f * Vec3{step.x * std::cos(turn) + step.z * std::sin(turn), step.y,
                                   step.z * std::cos(turn) - step.x * std::sin(turn)}};
    };
    f.step();
    CHECK(f.players[1].knockback.pushed());
    CHECK(f.players[1].knockback ==
          shovedBy(Vec3{0, 0, strideOf(f.players[0].actor)}, f.players[1].actor));
}

TEST_CASE("a step that meets a barrel and a member together shoves the member only by what the "
          "barrel leaves it",
          "[game][party-motion][party-collision][motion-order]") {
    // The first item pass puts the step's end out of the barrel before PlayerCollidePlayers
    // takes the step (pmotion.c 1124-1157).
    Fixture f;
    standInTheWay(f);
    f.events.itemStep = [](usize i, const Vec3& from, const Vec3& to) {
        return i == 0 ? Vec3{to.x, to.y, std::min(to.z, from.z + kBarrelLeaves)} : to;
    };
    f.step();
    CHECK(f.players[1].knockback.pushed());
    CHECK(f.players[1].knockback == shovedBy(Vec3{0, 0, kBarrelLeaves}, f.players[1].actor));
}

TEST_CASE("IT passes on the raw step even when a creature stops it",
          "[game][party-motion][party-collision][motion-order][it]") {
    Fixture f;
    standInTheWay(f);
    std::vector<usize> tagged;
    f.events.perform = [&](usize i, PartyMotion::Action action) {
        if (action == PartyMotion::Action::Tagged) {
            tagged.push_back(i);
        }
    };
    f.events.resolveMovement = [](usize i, const Vec3& from, const Vec3& to, bool) -> CreatureStep {
        return {i == 0 ? Vec3{from.x, to.y, from.z} : to};
    };
    f.players[0].itTicks = PartyMotion::kItHold + 1;
    f.step();
    CHECK(tagged == std::vector<usize>{1});
    CHECK(f.players[0].itTicks == 0);
    // Tagged in the walker's turn, it counts on by the step's ticks in its own.
    CHECK(f.players[1].itTicks == 1 + 2);
}

TEST_CASE("a member waiting on an exit is not shoved but still holds the step out",
          "[game][party-motion][party-collision][motion-order][it]") {
    // PlayerCollidePlayers shoves no one whose exit wait (idle_timer, +0x950) runs, and still
    // puts the step out of them and passes IT (pmotion.c 1164-1189).
    Fixture f;
    standInTheWay(f);
    const Vec3 waiting = f.players[1].actor.position();
    REQUIRE_FALSE(f.players[1].exitWait.step(true, 2));
    REQUIRE(f.players[1].exitWait.ticks() > 0);
    std::vector<usize> tagged;
    f.events.perform = [&](usize i, PartyMotion::Action action) {
        if (action == PartyMotion::Action::Tagged) {
            tagged.push_back(i);
        }
    };
    f.players[0].itTicks = PartyMotion::kItHold + 1;
    f.step();
    CHECK_FALSE(f.players[1].knockback.pushed());
    CHECK(f.players[1].actor.position().z == Approx(waiting.z));
    const f32 apart = f.players[0].actor.reach() + f.players[1].actor.reach();
    CHECK(f.players[0].actor.position().z == Approx(waiting.z - apart));
    CHECK(tagged == std::vector<usize>{1});
}

TEST_CASE("two members walked into each other rest a whole width apart, and IT passes between "
          "them there",
          "[game][party-motion][party-collision][party-spacing][it]") {
    // PlayerCollidePlayers puts each step out to the mover's col_radius and the other's, the
    // classes' whole widths (pmotion.c 1155-1157, 4082-4097).
    Fixture f;
    std::vector<usize> tagged;
    f.events.perform = [&](usize i, PartyMotion::Action action) {
        if (action == PartyMotion::Action::Tagged) {
            tagged.push_back(i);
        }
    };
    const f32 apart = f.players[0].actor.reach() + f.players[1].actor.reach();
    REQUIRE(apart == Approx(3.0f));
    f.players[1].actor.place(Vec3{0, 0, 5});
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.inputs[1].move = MoveInput{Vec2{0, -1}, 1};
    const auto distance = [&f] {
        return glm::distance(f.players[0].actor.position(), f.players[1].actor.position());
    };
    for (s32 frame = 0; frame < 30; ++frame) {
        f.step();
    }
    CHECK(distance() == Approx(apart).margin(1e-4f));
    f.players[0].itTicks = PartyMotion::kItHold + 1;
    f.step();
    CHECK(tagged == std::vector<usize>{1});
    CHECK(distance() == Approx(apart).margin(1e-4f));
}

TEST_CASE("a step left within nine tenths of a width of a member it did not run into first is "
          "trimmed back toward it",
          "[game][party-motion][party-collision][party-spacing]") {
    // After the walls and the floor PlayerCollidePlayers meets the members again at 0.9 of the
    // mover's col_radius (0x80347BF0), and PlayerCollideWalls trims the step toward the point
    // out of the first it meets (pmotion.c 1320-1353, 3262-3302).
    Fixture f;
    std::array<PlayerRuntime, 3> players;
    players[0].actor.spawn(3, {}, nullptr, Vec3{0}, 0);
    players[1].actor.spawn(1, {}, nullptr, Vec3{0, 0, 3.1f}, 0);
    players[2].actor.spawn(2, {}, nullptr, Vec3{0, 0, 2.9f}, 0);
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    test::ScriptedMotion level;
    PartyMotion::step(players, f.inputs, false, 0, 2, kMotionFrame, f.collision, level);
    // The first pass puts the step out of the member at 3.1 alone, the first in seat order of
    // the two its end lies equally near; the blocking pass then holds it nine tenths of its
    // width and all of the other's off the one at 2.9.
    const f32 held =
        PartyCollision::kBlockShare * players[0].actor.reach() + players[2].actor.reach();
    CHECK(players[0].actor.position().x == 0.0f);
    CHECK(players[0].actor.position().z == Approx(2.9f - held));
}

/** A still member between two others held aloft, so that only it steps: put out of the one
 * behind it by the first pass, it is left inside nine tenths of a width of the one beside it,
 * whom it did not run into first. */
std::array<PlayerRuntime, 3> crowd() {
    std::array<PlayerRuntime, 3> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0, 0, -2}, 0);
    players[1].actor.spawn(1, {}, nullptr, Vec3{0}, 0);
    players[2].actor.spawn(2, {}, nullptr, Vec3{2.84f, 0, 1}, 0);
    return players;
}

TEST_CASE("the blocking pass leaves a still member the way out to its push velocity, as a native "
          "frame would carry it, at 60 Hz too",
          "[game][party-motion][party-collision][party-spacing][knockback]") {
    // PlayerCollideWalls adds what the trim does not take to light_vel times
    // gClockFrameReciprocal, the native frame's 30 (pmotion.c 3262-3302; clock.c 107-121), and
    // sets no hud_flags 4.
    constexpr f32 kUpdate = 1.0f / 60.0f;
    auto players = crowd();
    std::array<PlayInput, 4> inputs{};
    const Fixture floor; // for its flat floor
    test::MotionScript script;
    script.flying = [](usize i) { return i != 1; };
    test::ScriptedMotion level{script};
    // Where the first pass leaves it, out of the one behind it, the blocking pass meets the one
    // beside it and gives up the step on both axes, the way out sideways left over.
    const auto probe = crowd();
    Vec3 out{0, 0, 1};
    const Vec3 away = PartyCollision::block(probe, 1, Vec3{0}, out);
    REQUIRE(out == Vec3{0});
    REQUIRE(away.x == Approx(-0.01f).margin(1e-4f));
    REQUIRE(away.z == 0.0f);
    Knockback expected;
    (void)expected.step(kUpdate, players[1].actor.speed());
    (void)expected.kick(players[1].actor.yaw(), false);
    expected.pushOut(away);
    expected.endFrame();
    PartyMotion::step(players, inputs, false, 0, 1, kUpdate, floor.collision, level);
    CHECK(players[1].knockback == expected);
    CHECK_FALSE(players[1].knockback.pushed());
    CHECK(glm::length(players[1].actor.position()) == Approx(0.0f).margin(1e-5f));
    // Once, at the native frame's rate: the push carries it the way out over a native frame,
    // not over the update.
    const Vec3 carried = players[1].knockback.step(kUpdate, players[1].actor.speed());
    CHECK(carried.x == Approx(away.x * Knockback::kFrameRate * kUpdate));
}

TEST_CASE("the shared view's recheck takes the place of the first blocking pass, so a step "
          "pushes once",
          "[game][party-motion][party-collision][party-spacing][camera-limit]") {
    constexpr f32 kUpdate = 1.0f / 60.0f;
    auto players = crowd();
    std::array<PlayInput, 4> inputs{};
    const Fixture floor; // for its flat floor
    // An edge of the view that holds the still member half a unit on from where it stood: the
    // recheck's blocking pass finds nobody within nine tenths of its width there.
    test::MotionScript script;
    script.limitMovement = [](usize i, const Vec3& before, const Vec3& after) {
        return i == 1 ? before + Vec3{0, 0, 0.5f} : after;
    };
    script.flying = [](usize i) { return i != 1; };
    test::ScriptedMotion level{script};
    Knockback expected;
    (void)expected.step(kUpdate, players[1].actor.speed());
    (void)expected.kick(players[1].actor.yaw(), false);
    expected.endFrame();
    PartyMotion::step(players, inputs, false, 0, 1, kUpdate, floor.collision, level);
    CHECK(players[1].actor.position().z == Approx(0.5f));
    CHECK(players[1].knockback == expected);
}

TEST_CASE("the shared view's recheck meets the members at nine tenths of a width, trimming the "
          "step and shoving nobody",
          "[game][party-motion][party-collision][party-spacing][camera-limit]") {
    // The original limits the step to the view before its blocking pass (0x8008228C, then
    // pmotion.c 1320-1353).
    Fixture f;
    f.players[1].actor.place(Vec3{0, 0, 3.05f});
    f.inputs[3].move = MoveInput{Vec2{1, 0}, 1};
    // An edge of the view that sends the walk along +x on along +z instead.
    f.events.limitMovement = [](usize i, const Vec3& before, const Vec3& after) {
        return i == 0 ? Vec3{before.x, after.y, before.z + 0.3f} : after;
    };
    f.step();
    const f32 held =
        PartyCollision::kBlockShare * f.players[0].actor.reach() + f.players[1].actor.reach();
    CHECK(f.players[0].actor.position().x == 0.0f);
    CHECK(f.players[0].actor.position().z == Approx(3.05f - held));
    CHECK_FALSE(f.players[1].knockback.pushed());
}

TEST_CASE("without Auto Attack a body walking into an enemy is held where its step first meets "
          "it, never slid round it",
          "[game][party-motion][collision][auto-attack-off]") {
    // PlayerCollideItems puts a step that meets one of the swarm out to the whole width and the
    // body's radius cut to a whole number, 2.5 here, inside the 3 it is met within;
    // PlayerCollideWalls takes back each ground axis of the step that heads on toward that point
    // and leaves the way to it to the push velocity (pmotion.c 4195-4232, 3262-3302). A walk into
    // it, straight on or a little aside, is held where the step that would end within its reach
    // began: the push, held to half the pace, carries no later step's end past that point either.
    const bool aside = GENERATE(false, true);
    CAPTURE(aside);
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    PlayerActor& walker = f.players[0].actor;
    const Vec3 start{aside ? 0.6f : 0.0f, 0, 0};
    walker.place(start);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    auto& enemies = opponents.enemies();
    enemies.open(device, test::deathArchive(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto foe = enemies.spawn(
        {.kind = kDeathKind, .tier = 1, .position = {0, 0, 6}, .placed = true, .asleep = true}, {});
    REQUIRE(foe);
    const Vec3 at = enemies.positionOf(*foe);
    const f32 reach = walker.reach() + enemies.radiusOf(*foe);
    REQUIRE(reach == 3);
    f.events.resolveMovement = [&](usize i, const Vec3& from, const Vec3& to, bool walled) {
        return opponents.resolveMovement(f.players[i].actor, from, to, {.walled = walled});
    };
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    const auto across = [&] {
        return glm::length(Vec2{walker.position().x - at.x, walker.position().z - at.z});
    };
    f32 nearest = across();
    std::optional<Vec3> held;
    for (s32 frame = 0; frame < 60; ++frame) {
        const Vec3 before = walker.position();
        f.step();
        CAPTURE(frame, walker.position().x, walker.position().z);
        nearest = std::min(nearest, across());
        CHECK(walker.position().x == start.x);
        if (held) {
            CHECK(walker.position() == *held);
        } else if (walker.position() == before) {
            held = walker.position();
        }
    }
    CAPTURE(nearest);
    REQUIRE(held);
    CHECK(nearest >= reach - 1e-4f);
    CHECK(nearest < reach + strideOf(walker));
    opponents.close();
}

TEST_CASE("the way out a creature leaves a step goes to the push velocity, which carries the body "
          "on at no more than half its pace without showing a push",
          "[game][party-motion][collision][auto-attack-off]") {
    // PlayerCollideWalls adds the way to the point a creature puts the step out to, where the step
    // does not head back to it, to light_vel times gClockFrameReciprocal (pmotion.c 3262-3302),
    // which do_players holds to half the pace (player.c 2309-2323).
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    bool met = true;
    f.events.resolveMovement = [&](usize i, const Vec3& from, const Vec3& to,
                                   bool) -> CreatureStep {
        if (i == 0 && std::exchange(met, false)) {
            return {Vec3{from.x, to.y, from.z}, Vec3{0, 0, 0.4f}};
        }
        return {to};
    };
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.step();
    const PlayerActor& walker = f.players[0].actor;
    CHECK(walker.position() == Vec3{0});
    // With the stick let go, the push alone carries the body.
    f.inputs[3].move = MoveInput{};
    f.step();
    CHECK(walker.position().x == 0);
    CHECK(walker.position().z == Approx(0.5f * strideOf(walker)));
    CHECK_FALSE(f.players[0].knockback.pushed());
}

TEST_CASE("a body standing still on a floor that has not moved, or over none, meets the creatures "
          "as held by the level; one walking, or one whose floor has moved under it, does not",
          "[game][party-motion][collision][auto-attack-off]") {
    // PlayerCollideFloor answers 0 for a step under a thousandth along the ground on a floor no
    // more than a thousandth from the one stood on, 1 where the floor under the body moved, and
    // -2 over no floor (pmotion.c 4351, 4365-4377, 4381-4398); any answer but 1 counts as a wall
    // (1240-1242). A lift that carries its rider does not move floor_base.
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    constexpr s32 kLift = 7;
    CollisionTriangle first;
    first.vertices = {Vec3{-10, 0, -10}, Vec3{10, 0, 10}, Vec3{10, 0, -10}};
    first.object = kLift;
    first.objectFlags |= FloorRiding::kMoving;
    CollisionTriangle second = first;
    second.vertices = {Vec3{-10, 0, -10}, Vec3{-10, 0, 10}, Vec3{10, 0, 10}};
    f.collision.build({first, second});
    const std::array<s32, 1> moving{kLift};
    f.collision.setMovingObjects(moving);
    f.collision.setObjectTransform(kLift, Mat4{1.0f});
    std::vector<bool> asked;
    f.events.resolveMovement = [&](usize i, const Vec3&, const Vec3& to,
                                   bool walled) -> CreatureStep {
        if (i == 0) {
            asked.push_back(walled);
        }
        return {to};
    };
    // Standing on the lift while it stays where it is.
    f.step();
    REQUIRE(f.players[0].floor.object == kLift);
    f.step();
    // Walking.
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.step();
    f.inputs[3].move = MoveInput{};
    // Standing while the lift carries the body up half a unit, then once it has stopped.
    f.collision.setObjectTransform(kLift, glm::translate(Mat4{1.0f}, Vec3{0, 0.5f, 0}));
    f.step();
    CHECK(f.players[0].actor.position().y == Approx(0.5f));
    f.step();
    // Standing high over the lift, with no floor within the probe's reach.
    f.players[0].actor.place(Vec3{0, 20, 0});
    REQUIRE_FALSE(FloorRiding::support(f.players[0].actor, f.collision));
    f.step();
    CHECK(asked == std::vector<bool>{true, true, false, false, true, true});
}

TEST_CASE("without Auto Attack a body walking along a wall or the edge of a drop into an enemy "
          "stops dead, with nothing left to push it on",
          "[game][party-motion][collision][auto-attack-off]") {
    // A wall met (fn_80088714), or a floor that pulls the step back from an edge (an answer of
    // PlayerCollideFloor's other than 1), sets wallResult (pmotion.c 1196-1242). A step with it
    // set that meets a creature loses its way along the ground, as under Auto Attack, and never
    // reaches PlayerCollideWalls, so it leaves the push velocity nothing (1412-1417).
    const bool ledge = GENERATE(false, true);
    CAPTURE(ledge);
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    constexpr f32 kSide = 1.0f; // the wall, or the floor's edge, along x = 1
    const auto face = [](const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& normal) {
        CollisionTriangle out;
        out.vertices = {a, b, c};
        out.normal = normal;
        return out;
    };
    const Vec3 up{0, 1, 0};
    const f32 floorEnd = ledge ? kSide : 100.0f;
    std::vector<CollisionTriangle> faces{
        face({-100, 0, -100}, {floorEnd, 0, -100}, {floorEnd, 0, 100}, up),
        face({-100, 0, -100}, {floorEnd, 0, 100}, {-100, 0, 100}, up)};
    if (!ledge) {
        const Vec3 back{-1, 0, 0};
        faces.push_back(face({kSide, 0, -100}, {kSide, 10, -100}, {kSide, 10, 100}, back));
        faces.push_back(face({kSide, 0, -100}, {kSide, 10, 100}, {kSide, 0, 100}, back));
    }
    f.collision.build(faces);
    PlayerActor& walker = f.players[0].actor;
    walker.place({-1, 0, 0});
    // The wall holds the body a width off; the edge, a width ahead along its way.
    const f32 along =
        ledge ? kSide - walker.reach() / std::numbers::sqrt2_v<f32> : kSide - walker.reach();
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    auto& enemies = opponents.enemies();
    enemies.open(device, test::deathArchive(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kDeathKind));
    const auto foe = enemies.spawn({.kind = kDeathKind,
                                    .tier = 1,
                                    .position = {along - 1.5f, 0, 8},
                                    .placed = true,
                                    .asleep = true},
                                   {});
    REQUIRE(foe);
    const Vec3 at = enemies.positionOf(*foe);
    const f32 reach = walker.reach() + enemies.radiusOf(*foe);
    f.events.resolveMovement = [&](usize i, const Vec3& from, const Vec3& to, bool walled) {
        return opponents.resolveMovement(f.players[i].actor, from, to, {.walled = walled});
    };
    // Into the wall or toward the drop, and on along it.
    f.inputs[3].move = MoveInput{glm::normalize(Vec2{1, 1}), 1};
    std::optional<Vec3> held;
    for (s32 frame = 0; frame < 90; ++frame) {
        const Vec3 before = walker.position();
        f.step();
        CAPTURE(frame, walker.position().x, walker.position().z);
        if (held) {
            CHECK(walker.position() == *held);
        } else if (walker.position() == before) {
            held = walker.position();
        }
    }
    REQUIRE(held);
    CHECK(held->x == Approx(along).margin(0.05f));
    // Out of reach as the original's contact test measures it, by fqdist (combat.c 549-555).
    const f32 across = approximateFlatLength(*held - at);
    CHECK(across >= reach - 1e-4f);
    CHECK(across < reach + strideOf(walker));
    // With the enemy gone and the stick let go, nothing carries the body on.
    f.events.resolveMovement = nullptr;
    f.inputs[3].move = MoveInput{};
    f.step();
    CAPTURE(held->x, held->z, walker.position().x, walker.position().z);
    CHECK(walker.position() == *held);
    opponents.close();
}

TEST_CASE("a levitating body walks without a footfall", "[game][screens][party-motion][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    for (const bool levitating : {false, true}) {
        CAPTURE(levitating);
        Fixture f;
        test::FakeRenderDevice device;
        f.players[0].figure =
            PlayerFigure::load(device, root, f.players[0].actor.save(), Entrance::Skip);
        REQUIRE(f.players[0].figure);
        auto& inventory = f.players[0].actor.save().progress().inventory;
        inventory.addPowerup(powerup::kSpecial, powerup::kLevitation, 0, 60);
        inventory.powerups[0].on = levitating;
        s32 footfalls = 0;
        f.events.advanceTurbo = [](usize, s32, f32) {};
        f.events.perform = [&](usize, PartyMotion::Action action) {
            footfalls += action == PartyMotion::Action::FirstFoot ||
                                 action == PartyMotion::Action::SecondFoot
                             ? 1
                             : 0;
        };
        f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
        for (s32 frame = 0; frame < 120; ++frame) {
            f.step();
        }
        CHECK(f.players[0].actor.position().z > 0);
        CHECK((footfalls > 0) == !levitating);
    }
}

TEST_CASE("a shield borne on the arm steps on its first foot every cycle, but not while levitating",
          "[game][screens][party-motion][shield][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    const u32 shield = GENERATE(armor::kReflect, armor::kFireArmor, armor::kElectricArmor);
    for (const bool levitating : {false, true}) {
        CAPTURE(shield, levitating);
        Fixture f;
        test::FakeRenderDevice device;
        f.players[0].figure =
            PlayerFigure::load(device, root, f.players[0].actor.save(), Entrance::Skip);
        REQUIRE(f.players[0].figure);
        auto& inventory = f.players[0].actor.save().progress().inventory;
        inventory.addPowerup(powerup::kArmor, shield, 0, 60);
        inventory.addPowerup(powerup::kSpecial, powerup::kLevitation, 0, 60);
        for (PowerupSlot& slot : inventory.powerups) {
            if (slot.kind == powerup::kSpecial) {
                slot.on = levitating;
            }
        }
        std::vector<PartyMotion::Action> feet;
        f.events.advanceTurbo = [](usize, s32, f32) {};
        f.events.perform = [&](usize, PartyMotion::Action action) {
            if (action == PartyMotion::Action::FirstFoot ||
                action == PartyMotion::Action::SecondFoot) {
                feet.push_back(action);
            }
        };
        f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
        for (s32 frame = 0; frame < 120; ++frame) {
            f.step();
        }
        CHECK(f.players[0].figure->animator().action() == PlayerAnimator::Action::ShieldRun);
        CHECK(feet.empty() == levitating);
        CHECK(std::ranges::all_of(
            feet, [](PartyMotion::Action foot) { return foot == PartyMotion::Action::FirstFoot; }));
    }
}

TEST_CASE("the combo button with half the meter lifts a warrior's partner ahead, flings it at "
          "frame thirty and lets it go four seconds on",
          "[game][screens][party-motion][combo][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    Fixture f;
    test::FakeRenderDevice device;
    for (PlayerRuntime& player : f.players) {
        player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
    }
    f.players[1].actor.place(Vec3{0, 0, 3}); // three ahead of player 3's warrior, facing +z
    std::vector<std::string> impacts;
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [&](usize i, PartyMotion::Action action) {
        if (action == PartyMotion::Action::ComboStart) {
            f.calls.push_back("combo" + std::to_string(i));
        }
    };
    f.events.comboImpact = [&](usize flier, usize thrower, f32 blow, const Vec3&, const Vec3&) {
        impacts.push_back(std::to_string(flier) + "by" + std::to_string(thrower) + "for" +
                          std::to_string(static_cast<s32>(blow)));
        return ComboImpact{};
    };
    f.inputs[3].combo = true;
    // Without half the meter nothing happens; with it the pair are tied.
    f.step();
    CHECK_FALSE(f.players[0].combo.active());
    f.players[0].turbo.add(ComboMove::kMeterNeeded);
    f.step();
    REQUIRE(f.players[0].combo.role == ComboRole::Grabber);
    REQUIRE(f.players[1].combo.role == ComboRole::Held);
    CHECK(f.calls == std::vector<std::string>{"select0", "select1", "combo0", "select0"});
    CHECK(f.players[0].figure->animator().action() == PlayerAnimator::Action::ComboAct1);
    CHECK(f.players[1].combo.riding);
    // The partner hangs on the warrior's DUMMY node (which rides the root's own motion
    // through the move) and plays COMBOWAR1, heeding nothing.
    f.inputs[1].move = MoveInput{Vec2{1, 0}, 1};
    f.inputs[1].attack = true;
    f.step();
    CHECK(f.players[1].figure->animator().action() == PlayerAnimator::Action::ComboWar1);
    CHECK(f.players[1].actor.position().x == Approx(0.0f).margin(0.5f));
    CHECK(glm::distance(f.players[1].actor.position(), f.players[0].actor.position()) < 4.0f);
    // Frame thirty lets it fly along the warrior's facing; the warrior's move plays on.
    s32 frames = 2;
    while (f.players[1].combo.role == ComboRole::Held && frames < 60) {
        f.step();
        ++frames;
    }
    REQUIRE(f.players[1].combo.role == ComboRole::Thrown);
    CHECK(frames == 31);
    CHECK_FALSE(f.players[1].combo.riding);
    CHECK(ComboMove::flies(f.players[1].combo));
    const f32 before = f.players[1].actor.position().z;
    f.step();
    CHECK(f.players[1].figure->animator().action() == PlayerAnimator::Action::ComboWar2);
    CHECK(f.players[1].actor.position().z ==
          Approx(before + ComboMove::kFlightSpeed / 30.0f).margin(0.01f));
    CHECK(impacts.back() == "1by0for50");
    // Four seconds on the pair are let go of; the pinball lands and stands again.
    s32 ticks = 2; // the step just taken flew too
    while (f.players[1].combo.active() && ticks < 600) {
        f.step();
        ticks += 2;
    }
    CHECK(ticks == ComboMove::kFlightTicks);
    CHECK_FALSE(f.players[0].combo.active());
    CHECK(f.players[1].figure->animator().action() == PlayerAnimator::Action::ComboWar3);
    // The flight stopped at the floor's edge, a width inside it, rather than over the void.
    CHECK(f.players[1].actor.position().z == Approx(100.0f - f.players[1].actor.reach()));
    CHECK(f.players[1].actor.position().y == 0.0f);
    f.inputs[1].attack = false;
    const f32 landed = f.players[1].actor.position().x;
    for (s32 i = 0; i < 30; ++i) {
        f.step();
    }
    CHECK(f.players[1].figure->animator().action() != PlayerAnimator::Action::ComboWar3);
    CHECK(f.players[1].actor.position().x > landed + 0.5f); // its own stick again
}

TEST_CASE("a potion asked for first, or a legend item yet to be thrown, keeps the combo button "
          "from taking hold",
          "[game][screens][party-motion][combo][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    using Action = PlayerAnimator::Action;
    test::FakeRenderDevice device;
    struct Try {
        bool potion = false;   ///< a potion button held with the combo's
        bool carrying = false; ///< a potion to use
        bool bearer = false;   ///< bringing the boss's legend item into its fight
    };
    const auto attempt = [&](const Try& asked, Fixture& f) {
        for (PlayerRuntime& player : f.players) {
            player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
            REQUIRE(player.figure);
            player.floor.object = 0;
        }
        f.players[1].actor.place(Vec3{0, 0, 3}); // three ahead of player 3's warrior
        f.players[0].turbo.add(ComboMove::kMeterNeeded);
        if (asked.carrying) {
            f.players[0].actor.save().progress().inventory.addPotions(1, 1);
        }
        f.events.advanceTurbo = [](usize, s32, f32) {};
        f.events.perform = [&f](usize i, PartyMotion::Action action) {
            if (action == PartyMotion::Action::NoPotion) {
                f.calls.push_back("help" + std::to_string(i));
            }
        };
        f.events.bearsLegend = [bearer = asked.bearer](usize i) { return bearer && i == 0; };
        f.inputs[3].combo = true;
        f.inputs[3].usePotion = asked.potion;
        f.step();
    };
    SECTION("the combo alone takes hold") {
        Fixture f;
        attempt({}, f);
        CHECK(f.players[0].combo.role == ComboRole::Grabber);
        CHECK(f.players[0].figure->animator().action() == Action::ComboAct1);
    }
    SECTION("a potion asked for goes instead, carried or not") {
        Fixture carried;
        attempt({.potion = true, .carrying = true}, carried);
        CHECK_FALSE(carried.players[0].combo.active());
        CHECK(carried.players[0].figure->animator().action() == Action::UsePotion);
        Fixture none;
        attempt({.potion = true}, none);
        CHECK_FALSE(none.players[0].combo.active());
        CHECK(none.calls == std::vector<std::string>{"help0", "select0", "select1"});
    }
    SECTION("once its potion has gone, the button still held no longer stands in the way") {
        Fixture f;
        attempt({.potion = true, .carrying = true}, f);
        REQUIRE(f.players[0].figure->animator().conjuring());
        bool conjuring = true; // as the step that took hold began
        s32 frames = 0;
        while (!f.players[0].combo.active() && frames < 120) {
            conjuring = f.players[0].figure->animator().conjuring();
            f.step();
            ++frames;
        }
        CHECK(f.players[0].combo.active());
        CHECK_FALSE(conjuring); // taken once the potion's gesture was over
        CHECK(frames > 1);
        CHECK(f.players[0].figure->animator().action() == Action::ComboAct1);
    }
    SECTION("a legend item's bearer takes hold of nobody") {
        Fixture f;
        attempt({.bearer = true}, f);
        CHECK_FALSE(f.players[0].combo.active());
        CHECK_FALSE(f.players[1].combo.active());
    }
}

TEST_CASE("a gassed warrior retches only while nothing is pressed: an attack is thrown, the combo "
          "takes hold and an empty potion button stands",
          "[game][screens][party-motion][combo][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    using Action = PlayerAnimator::Action;
    test::FakeRenderDevice device;
    Fixture f;
    for (PlayerRuntime& player : f.players) {
        player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
        REQUIRE(player.figure);
        player.floor.object = 0;
    }
    f.players[1].actor.place(Vec3{0, 0, 3}); // three ahead of player 3's warrior
    f.players[0].turbo.add(ComboMove::kMeterNeeded);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    const auto& animator = f.players[0].figure->animator();
    // One step gassed, the stick let go and `button` (when any) held.
    const auto gassed = [&](bool PlayInput::*button) {
        f.players[0].gagSeconds = 0.5f;
        f.inputs[3] = {};
        if (button != nullptr) {
            f.inputs[3].*button = true;
        }
        f.step();
        return animator.action();
    };
    SECTION("nothing pressed") {
        CHECK(gassed(nullptr) == Action::Gag);
    }
    SECTION("the attack held") {
        CHECK(gassed(&PlayInput::attack) == Action::Throw);
    }
    SECTION("a potion button with none carried") {
        CHECK(gassed(&PlayInput::usePotion) == Action::Ready);
    }
    SECTION("the combo button with a partner ahead") {
        CHECK(gassed(&PlayInput::combo) == Action::ComboAct1);
        CHECK(f.players[0].combo.role == ComboRole::Grabber);
    }
}

TEST_CASE("a potion button held on once its potion has gone asks for nothing: a gassed warrior "
          "retches, the attack is heard, and no second potion goes until the button comes up",
          "[game][screens][party-motion][potion][assets]") {
    // fn_80088938 skips a potion button whose potion has gone for its press (+0x956 & 0x80,
    // 0x80088AF8-0x80088B4C) and clears that latch only once every potion button is up
    // (0x80088B50-0x80088B60).
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    using Action = PlayerAnimator::Action;
    constexpr s32 kMostFrames = 120;
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    PlayerRuntime& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    player.floor.object = 0;
    player.actor.save().progress().inventory.addPotions(1, 2);
    s32 used = 0;
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [&used](usize i, PartyMotion::Action action) {
        used += i == 0 && action == PartyMotion::Action::UsePotion ? 1 : 0;
    };
    const auto& animator = player.figure->animator();
    // Held, the first potion goes and its gesture plays out.
    f.inputs[3].usePotion = true;
    bool conjured = false;
    for (s32 frame = 0; frame < kMostFrames && (!conjured || animator.conjuring()); ++frame) {
        f.step();
        conjured = conjured || animator.conjuring();
    }
    REQUIRE(conjured);
    REQUIRE_FALSE(animator.conjuring());
    REQUIRE(used == 1);
    REQUIRE(animator.potionLatched());
    SECTION("gassed, it retches") {
        player.gagSeconds = 0.5f;
        f.step();
        CHECK(animator.action() == Action::Gag);
    }
    SECTION("the attack is heard") {
        f.inputs[3].attack = true;
        f.step();
        CHECK(animator.action() == Action::Throw);
    }
    // Whatever was asked meanwhile, the button still held asks for no other potion.
    f.inputs[3].attack = false;
    for (s32 frame = 0; frame < kMostFrames; ++frame) {
        f.step();
    }
    CHECK(used == 1);
    // Up and down again, it is a fresh press.
    f.inputs[3].usePotion = false;
    f.step();
    f.inputs[3].usePotion = true;
    for (s32 frame = 0; frame < kMostFrames && used == 1; ++frame) {
        f.step();
    }
    CHECK(used == 2);
}

TEST_CASE("a step asks the level in phase order", "[game][screens][party-motion][motion-order]") {
    Fixture f;
    std::vector<std::string> log;
    f.events = orderLog(log);
    // Moving with attack held, a potion asked for without one.
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.inputs[3].attack = true;
    f.inputs[3].usePotion = true;
    f.step();
    CHECK(log == std::vector<std::string>{
                     "deathContact0", "restraint0", "perform0:NoPotion", "attackDeed0", "select0",
                     "flying0", "itemStep0", "resolveMovement0", "limitMovement0", "grabDeath0",
                     "deathContact1", "restraint1", "select1", "flying1", "itemStep1",
                     "resolveMovement1", "limitMovement1", "grabDeath1"});
    // Standing still with attack held, the attack is aimed as well.
    log.clear();
    f.inputs[3] = {};
    f.inputs[3].attack = true;
    f.step();
    CHECK(log == std::vector<std::string>{"deathContact0", "restraint0", "attackDeed0", "select0",
                                          "flying0", "itemStep0", "resolveMovement0",
                                          "limitMovement0", "grabDeath0", "aim0", "deathContact1",
                                          "restraint1", "select1", "flying1", "itemStep1",
                                          "resolveMovement1", "limitMovement1", "grabDeath1"});
    // A member off its feet is asked for no restraint.
    log.clear();
    f.inputs[3] = {};
    f.players[1].life = PlayerLife::InTower;
    f.step();
    CHECK(log == std::vector<std::string>{"deathContact0", "restraint0", "select0", "flying0",
                                          "itemStep0", "resolveMovement0", "limitMovement0",
                                          "grabDeath0", "flying1", "grabDeath1"});
}

TEST_CASE("a figure's step asks its melee sense, then its turbo, then its releases",
          "[game][screens][party-motion][motion-order][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.players[0].figure =
        PlayerFigure::load(device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    std::vector<std::string> log;
    f.events = orderLog(log);
    f.inputs[3].attack = true;
    f.inputs[3].attackPressed = true;
    f.step();
    CHECK(log == std::vector<std::string>{"deathContact0",    "restraint0",
                                          "attackDeed0",      "select0",
                                          "flying0",          "itemStep0",
                                          "resolveMovement0", "limitMovement0",
                                          "grabDeath0",       "aim0",
                                          "meleeSense0",      "advanceTurbo0",
                                          "deathContact1",    "restraint1",
                                          "select1",          "flying1",
                                          "itemStep1",        "resolveMovement1",
                                          "limitMovement1",   "grabDeath1"});
    // Held on, the throw lets its weapon go.
    f.inputs[3].attackPressed = false;
    std::vector<std::string> released;
    for (s32 frame = 0; frame < 120 && released.empty(); ++frame) {
        log.clear();
        f.step();
        if (std::ranges::any_of(
                log, [](const std::string& call) { return call.starts_with("perform0:"); })) {
            released = log;
        }
    }
    CHECK(released == std::vector<std::string>{"deathContact0",
                                               "restraint0",
                                               "attackDeed0",
                                               "select0",
                                               "flying0",
                                               "itemStep0",
                                               "resolveMovement0",
                                               "limitMovement0",
                                               "grabDeath0",
                                               "aim0",
                                               "meleeSense0",
                                               "advanceTurbo0",
                                               "perform0:ThrowWeapon",
                                               "deathContact1",
                                               "restraint1",
                                               "select1",
                                               "flying1",
                                               "itemStep1",
                                               "resolveMovement1",
                                               "limitMovement1",
                                               "grabDeath1"});
}

TEST_CASE("an unpressed walk asks for its swing once its step and Death's hold are settled, "
          "before its melee sense",
          "[game][screens][party-motion][motion-order][auto-melee][assets]") {
    // PlayerMotion forces Auto Attack's swing after the step's collision passes and the halo's
    // hold (PlayerCollideItems at 0x800826A0, PlayerGetTarget at 0x80082B88, the forced swing at
    // 0x80083040-0x800830D0).
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.players[0].figure =
        PlayerFigure::load(device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    std::vector<std::string> log;
    f.events = orderLog(log);
    f.events.automaticMeleeDeed = [&log](usize i, const Vec3&) {
        log.push_back(std::format("automaticMeleeDeed{}", i));
        return PlayerDeed::AutoMelee;
    };
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.step();
    CHECK(log == std::vector<std::string>{
                     "deathContact0", "restraint0", "select0", "flying0", "itemStep0",
                     "resolveMovement0", "limitMovement0", "grabDeath0", "automaticMeleeDeed0",
                     "meleeSense0", "advanceTurbo0", "deathContact1", "restraint1", "select1",
                     "flying1", "itemStep1", "resolveMovement1", "limitMovement1", "grabDeath1"});
    CHECK(f.players[0].figure->animator().meleeing());
}

TEST_CASE("a halo wearer whose walk takes hold of Death asks for no unpressed swing at him",
          "[game][party-motion][death][auto-melee][assets]") {
    // The halo's branch leaves PlayerMotion's choice before the forced swing is tried
    // (pmotion.c 1621-1639 against 0x80083040-0x800830D0), so the step that meets Death takes
    // hold of him; only a hold refused leaves the swing to strike him.
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    const bool holds = GENERATE(false, true);
    CAPTURE(holds);
    test::FakeRenderDevice device;
    Fixture f;
    auto& player = f.players[0];
    f.players[1].life = PlayerLife::InTower;
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    // Death stands ahead, where the walk's first step meets him.
    f.events.grabDeath = [holds](usize i, s32, bool may, f32) -> std::optional<Vec3> {
        return i == 0 && may && holds ? std::optional{Vec3{0, 0, 3}} : std::nullopt;
    };
    s32 asked = 0;
    f.events.automaticMeleeDeed = [&asked](usize, const Vec3&) {
        ++asked;
        return PlayerDeed::AutoMelee;
    };
    f.inputs[3].move = {{0, 1}, 1};
    f.step();
    CHECK(asked == (holds ? 0 : 1));
    CHECK(player.figure->animator().grabbingDeath() == holds);
    CHECK(player.figure->animator().meleeing() == !holds);
}

static_assert(std::is_abstract_v<PartyMotion::Level>);
static_assert(std::is_base_of_v<PartyCombo::Level, PartyMotion::Level>);
static_assert(!std::is_constructible_v<test::ScriptedMotion, test::MotionScript&&>,
              "a scripted level borrows its script, so it may not be made from a temporary");

TEST_CASE("a movement level with nothing scripted answers as a level with nothing in it",
          "[game][party-motion][motion-level]") {
    test::ScriptedMotion scripted;
    PartyMotion::Level& level = scripted;
    const Vec3 facing{0, 0, 1};
    const Vec3 from{1, 0, 1};
    const Vec3 to{2, 0, 3};
    level.perform(0, PartyMotion::Action::Melee);
    level.stepSelector(0, SelectorInput{}, 2);
    level.thrownImpact(0, 5);
    level.advanceTurbo(0, 2, 1.0f / 30);
    CHECK_FALSE(level.aim(0));
    CHECK(level.attackDeed(0, true, false, facing) == PlayerDeed::StrongAttack);
    CHECK(level.attackDeed(0, false, true, facing) == PlayerDeed::Attack);
    CHECK(level.automaticMeleeDeed(0, facing) == PlayerDeed::None);
    CHECK_FALSE(level.meleeSense(0, true, facing));
    CHECK_FALSE(level.deathContact(0, 0.0f));
    CHECK_FALSE(level.grabDeath(0, 2, true, 0.0f));
    CHECK_FALSE(level.chainsHeldMelee());
    CHECK(level.itemStep(0, from, to) == to);
    const CreatureStep met = level.resolveMovement(0, from, to, false);
    CHECK(met.to == to);
    CHECK(met.away == Vec3{0});
    CHECK(level.limitMovement(0, from, to) == to);
    CHECK_FALSE(level.startPoint());
    CHECK_FALSE(level.flying(0));
    CHECK_FALSE(level.bearsLegend(0));
    CHECK(level.restraint(0) == PartyMotion::Restraint{});
    CHECK(level.comboImpact(0, 1, ComboMove::kWarriorBlow, from, to) == ComboImpact{});
}

TEST_CASE("a scripted movement level asks its script as the script stands at each question",
          "[game][party-motion][motion-level]") {
    test::MotionScript script;
    const test::ScriptedMotion scripted{script};
    const PartyMotion::Level& level = scripted;
    const Vec3 facing{1, 0, 0};
    CHECK(level.attackDeed(1, false, true, facing) == PlayerDeed::Attack); // nothing scripted yet
    script.attackDeed = [&](usize index, bool strong, bool moved, const Vec3& toward) {
        CHECK(index == 1);
        CHECK_FALSE(strong);
        CHECK(moved);
        CHECK(toward == facing);
        return PlayerDeed::MeleeSlow;
    };
    script.meleeSense = [](usize, bool held, const Vec3&) {
        return MeleeSense{.range = MeleeRange::Step, .low = held};
    };
    script.limitMovement = [](usize, const Vec3& before, const Vec3&) { return before; };
    script.itemStep = [](usize index, const Vec3& from, const Vec3& to) {
        return index == 1 ? from : to;
    };
    script.flying = [](usize index) { return index == 1; };
    script.bearsLegend = [](usize index) { return index == 0; };
    script.restraint = [](usize index) {
        return PartyMotion::Restraint{.axisPace = 2.0f, .potionsBarred = index == 1};
    };
    script.comboImpact = [](usize index, usize, f32, const Vec3&, const Vec3& to) {
        return ComboImpact{.turns = to.z > 1.0f, .holds = index == 1};
    };
    script.chainHeldMelee = true;
    CHECK(level.attackDeed(1, false, true, facing) == PlayerDeed::MeleeSlow);
    CHECK(level.meleeSense(1, true, facing) == MeleeSense{.range = MeleeRange::Step, .low = true});
    CHECK(level.limitMovement(1, Vec3{0}, Vec3{0, 0, 2}) == Vec3{0});
    CHECK(level.itemStep(1, Vec3{0}, Vec3{0, 0, 2}) == Vec3{0});
    CHECK(level.itemStep(0, Vec3{0}, Vec3{0, 0, 2}) == Vec3{0, 0, 2});
    CHECK(level.flying(1));
    CHECK_FALSE(level.flying(0));
    CHECK(level.bearsLegend(0));
    CHECK_FALSE(level.bearsLegend(1));
    CHECK(level.restraint(1) == PartyMotion::Restraint{.axisPace = 2.0f, .potionsBarred = true});
    CHECK_FALSE(level.restraint(0).potionsBarred);
    // A flier's impact is asked of a level that may strike, as the script stands too.
    test::ScriptedMotion striking{script};
    CHECK(striking.comboImpact(1, 0, ComboMove::kWarriorBlow, Vec3{0}, Vec3{0, 0, 2}) ==
          ComboImpact{.turns = true, .holds = true});
    CHECK(striking.comboImpact(0, 1, ComboMove::kWarriorBlow, Vec3{0}, Vec3{0, 0, 1}) ==
          ComboImpact{});
    CHECK(level.chainsHeldMelee());
}

constexpr f32 kFrame = 1.0f / 30.0f;

/** A tree with a six-frame sequence of each action's name, so that any action can begin. */
TreeInfo everyActionTree() {
    TreeInfo tree;
    tree.name = "ACTIONS";
    TreeNodeInfo root;
    root.name = "ROOT";
    root.type = 1;
    tree.nodes.push_back(root);
    for (const std::string_view name : PlayerAnimator::kSequenceNames) {
        TreeSequenceInfo sequence;
        sequence.name = name;
        sequence.frames = 6;
        sequence.repeats = name == PlayerAnimator::kSequenceNames.front();
        tree.sequences.push_back(sequence);
    }
    return tree;
}

/** What party motion makes of a deed, a bit each. */
namespace deed_read {
constexpr u32 kHoldsFacing = 1U << 0U; ///< a swing it starts keeps the facing against the stick
constexpr u32 kGivesWay = 1U << 1U;    ///< a pending gesture is made in its place
constexpr u32 kAimed = 1U << 2U;       ///< standing still, the body turns to the assisted target
constexpr u32 kSenses = 1U << 3U;      ///< asked unpressed, it asks where the nearest target is
} // namespace deed_read

/** What party motion makes of a deed: the deed_read bits it earns. */
struct DeedReading {
    PlayerDeed deed;
    u32 reads;
};

/** The deed_read bits a step gives `deed`: asked by the attack button of a body standing with
 * no figure, whether a pending gesture is made in its place and whether it turns to the
 * assisted target; asked by an unpressed walking contact of the warrior of the archives at
 * `root`, whether it asks the melee sense. */
u32 stepReadsOf(PlayerDeed deed, const std::filesystem::path& root) {
    u32 reads = 0;
    {
        Fixture f;
        f.events.perform = [](usize, PartyMotion::Action) {};
        f.events.attackDeed = [deed](usize, bool, bool, const Vec3&) { return deed; };
        f.players[0].gesture = PlayerDeed::Pick;
        f.inputs[3].attack = true;
        f.step();
        reads |= f.players[0].gesture == PlayerDeed::None ? deed_read::kGivesWay : 0U;
    }
    {
        Fixture f;
        s32 aimed = 0;
        f.events.perform = [](usize, PartyMotion::Action) {};
        f.events.attackDeed = [deed](usize, bool, bool, const Vec3&) { return deed; };
        f.events.aim = [&aimed](usize i) -> std::optional<Vec3> {
            aimed += i == 0 ? 1 : 0;
            return Vec3{5, 3, 10};
        };
        f.inputs[3].attack = true;
        f.step();
        reads |= aimed > 0 ? deed_read::kAimed : 0U;
    }
    test::FakeRenderDevice device;
    Fixture f;
    f.players[0].figure =
        PlayerFigure::load(device, root, f.players[0].actor.save(), Entrance::Skip);
    REQUIRE(f.players[0].figure);
    s32 asked = 0;
    s32 sensed = 0;
    f.events.perform = [](usize, PartyMotion::Action) {};
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.automaticMeleeDeed = [deed, &asked](usize, const Vec3&) {
        ++asked;
        return deed;
    };
    f.events.meleeSense = [&sensed](usize, bool, const Vec3&) {
        ++sensed;
        return MeleeSense{};
    };
    f.inputs[3].move = MoveInput{Vec2{0, 1}, 1};
    f.step();
    REQUIRE(asked == 1);
    return reads | (sensed > 0 ? deed_read::kSenses : 0U);
}

/** How party motion reads `deed`: whether `actor`, facing along +z, holds its facing against a
 * stick pushed along +x, and what a step gives it. */
DeedReading readingOf(PlayerDeed deed, const PlayerActor& actor,
                      const std::filesystem::path& root) {
    const MoveInput across{Vec2{1, 0}, 1};
    const MoveInput planned =
        PartyMotion::attackMove(actor, nullptr, across, deed, 0.0f, kFrame, false);
    const u32 holds = planned.direction != across.direction ? deed_read::kHoldsFacing : 0U;
    return {.deed = deed, .reads = holds | stepReadsOf(deed, root)};
}

TEST_CASE("each deed keeps the turn, gesture, aim and melee sense party motion gives it",
          "[game][party-motion][deed-sets]") {
    // Per deed: its deed_read bits.
    constexpr std::array<DeedReading, kPlayerDeedCount> kReadings{{
        {PlayerDeed::None, deed_read::kGivesWay},
        {PlayerDeed::Attack, deed_read::kAimed},
        {PlayerDeed::UsePotion, 0},
        {PlayerDeed::ThrowPotion, 0},
        {PlayerDeed::Die, 0},
        {PlayerDeed::Flinch, 0},
        {PlayerDeed::Spike, 0},
        {PlayerDeed::Reel, 0},
        {PlayerDeed::TurboStrong, 0},
        {PlayerDeed::TurboFull, 0},
        {PlayerDeed::Shove, 0},
        {PlayerDeed::Defend, 0},
        {PlayerDeed::StrongAttack, deed_read::kAimed},
        {PlayerDeed::ShieldPotion, 0},
        {PlayerDeed::FallBack, 0},
        {PlayerDeed::FallForward, 0},
        {PlayerDeed::HurlLegend, 0},
        {PlayerDeed::ThrowLegend, 0},
        {PlayerDeed::ShootLegend, 0},
        {PlayerDeed::Grabbed, 0},
        {PlayerDeed::Thrown, 0},
        {PlayerDeed::Webbed, 0},
        {PlayerDeed::Melee, deed_read::kHoldsFacing | deed_read::kAimed},
        {PlayerDeed::MeleeLow, deed_read::kAimed},
        {PlayerDeed::MeleeSlow, deed_read::kAimed},
        {PlayerDeed::MeleeSlowLow, deed_read::kAimed},
        {PlayerDeed::AutoMelee,
         deed_read::kHoldsFacing | deed_read::kGivesWay | deed_read::kSenses},
        {PlayerDeed::AutoMeleeLow, deed_read::kGivesWay | deed_read::kSenses},
        {PlayerDeed::SuperShot, 0},
        {PlayerDeed::Hammer, deed_read::kAimed},
        {PlayerDeed::Breathe, deed_read::kAimed},
        {PlayerDeed::FireLeft, deed_read::kAimed},
        {PlayerDeed::FireRight, deed_read::kAimed},
        {PlayerDeed::Pick, 0},
        {PlayerDeed::Gag, 0},
        {PlayerDeed::DeathGrab, 0},
        {PlayerDeed::Whirled, 0},
        {PlayerDeed::Combo, 0},
        {PlayerDeed::ComboHeld, 0},
        {PlayerDeed::ComboThrown, 0},
    }};
    const auto root = test::turboAssets();
    const Fixture standing;
    for (usize i = 0; i < kPlayerDeedCount; ++i) {
        CAPTURE(i);
        const auto deed = static_cast<PlayerDeed>(i);
        REQUIRE(kReadings[i].deed == deed);
        const DeedReading reading = readingOf(deed, standing.players[0].actor, root);
        CHECK(reading.reads == kReadings[i].reads);
    }
}

TEST_CASE("a step's pace is what the animator's last update left, whatever is asked",
          "[game][party-motion][deed-sets]") {
    // PlayerMotion steps by the A48 the last DoPlayerAction stored (0x80081C08), keyed on the
    // action that call was entered with (0x800AC0A0).
    const auto tree = everyActionTree();
    PlayerAnimator ready;
    REQUIRE(ready.bind(tree, Entrance::Skip));
    CHECK(PartyMotion::actionPace(nullptr) == 1.0f);
    CHECK(PartyMotion::actionPace(&ready) == 1.0f);
    auto swinging = ready;
    swinging.update(PlayerMotion::Stand, 1, kFrame, PlayerDeed::Melee);
    REQUIRE(swinging.action() == PlayerAnimator::Action::Quick1);
    CHECK(PartyMotion::actionPace(&swinging) == 1.0f);
    swinging.update(PlayerMotion::Stand, 1, kFrame, PlayerDeed::Melee);
    REQUIRE(swinging.action() == PlayerAnimator::Action::Quick1);
    CHECK(PartyMotion::actionPace(&swinging) == PlayerAnimator::kQuickMeleePace);
    CHECK(PartyMotion::actionPace(nullptr, true) == PlayerAnimator::kWebPace);
    CHECK(PartyMotion::actionPace(&swinging, true) == PlayerAnimator::kWebPace);
}
} // namespace

TEST_CASE("the Robotron scheme walks the camera's way facing its walk and faces the mouse to shoot",
          "[controls][cursor][party-motion][robotron][assets]") {
    const auto root = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::FakeRenderDevice device;
    Fixture f;
    f.players[1].life = PlayerLife::InTower;
    auto& player = f.players[0];
    player.figure = PlayerFigure::load(device, root, player.actor.save(), Entrance::Skip);
    REQUIRE(player.figure);
    f.events.advanceTurbo = [](usize, s32, f32) {};
    f.events.perform = [](usize, PartyMotion::Action) {};
    // The mouse points east; the camera looks along +z, so W is +z, S -z, A -x and D +x.
    const auto key = GENERATE(Key::W, Key::S, Key::A, Key::D);
    CAPTURE(static_cast<int>(key));
    Vec3 way{0, 0, 1};
    if (key == Key::S) {
        way = Vec3{0, 0, -1};
    } else if (key == Key::A) {
        way = Vec3{-1, 0, 0};
    } else if (key == Key::D) {
        way = Vec3{1, 0, 0};
    }
    Input keyboard;
    keyboard.setKey(key, true);
    auto& input = f.inputs[3];
    input.move = readMoveInput(keyboard, PlayBindings{}, true, kNoPad);
    REQUIRE(input.move.magnitude == 1.0f);
    input.aimDirection = Vec3{1, 0, 0};
    input.freeMove = true;
    bool firing = false;
    bool planted = false;
    SECTION("walking faces the walk, not the mouse") {}
    SECTION("holding the quick attack turns the body to the mouse and keeps it walking") {
        input.attack = true;
        firing = true;
    }
    SECTION("holding the slow attack turns the body to the mouse and all but plants it") {
        input.strongAttack = true;
        firing = true;
        planted = true;
    }
    for (s32 frame = 0; frame < 120; ++frame) {
        f.step();
    }
    const auto& animator = player.figure->animator();
    const Vec3 before = player.actor.position();
    f.step();
    const Vec3 step = player.actor.position() - before;
    if (firing) {
        CHECK(player.actor.yaw() == Approx(std::atan2(1.0f, 0.0f)));
        CHECK(player.cursorAiming);
        if (planted) {
            // The slow swing keeps the body to its creep, as it does under any scheme.
            CHECK(glm::length(step) < 0.05f);
        } else {
            // The keys still walk the camera's way in the strafe gait a moving shot takes,
            // the body sidestepping or backing when the walk is not the mouse's way.
            REQUIRE(glm::length(step) > 0.0001f);
            CHECK(glm::dot(glm::normalize(step), way) == Approx(1.0f).margin(0.001f));
            CHECK(animator.strafing());
        }
    } else {
        CHECK_FALSE(animator.strafing());
        CHECK(animator.running());
        CHECK(animator.moveScale() == Approx(PlayerAnimator::kRunPace));
        CHECK(glm::length(step) ==
              Approx(player.actor.speed() * PlayerAnimator::kRunPace / 30.0f).margin(0.0001f));
        CHECK(glm::dot(glm::normalize(step), way) == Approx(1.0f).margin(0.001f));
        CHECK(player.actor.yaw() == Approx(std::atan2(way.x, way.z)).margin(0.001f));
        CHECK_FALSE(player.cursorAiming);
    }
}
