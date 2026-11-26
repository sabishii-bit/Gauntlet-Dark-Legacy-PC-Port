#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/assets/AnimationSet.h"
#include "engine/core/Types.h"

#include "TestSupport.h"
#include "game/characters/ClassData.h"
#include "game/players/PlayerAnimator.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;
using Action = PlayerAnimator::Action;

constexpr s32 kTicks = 2; ///< per frame at thirty frames a second
constexpr f32 kStep = 1.0f / 30.0f;

/** The class sequences with their real lengths, each sliding the one node along x by its
 * own index so the pose tells which is playing. */
TreeInfo classTree() {
    TreeInfo tree;
    tree.name = "WAR";
    TreeNodeInfo root;
    root.name = "L1ROOT";
    root.type = 1;
    tree.nodes.push_back(root);
    struct Entry {
        const char* name;
        s32 frames;
        s32 rate;
        bool repeats;
    };
    const std::array<Entry, 24> entries{
        {{"READY", 60, 30, true},        {"IDLE1", 150, 45, false},
         {"IDLE2", 71, 30, false},       {"IDLE2_LOOP", 69, 30, true},
         {"START", 60, 30, false},       {"WALK1", 12, 30, false},
         {"WALK2", 11, 30, false},       {"RUN1", 10, 30, false},
         {"RUN2", 10, 30, false},        {"THROW1S", 10, 24, false},
         {"THROW1", 3, 24, false},       {"THROW1R", 10, 24, false},
         {"THROW2S", 10, 24, false},     {"THROW2", 2, 24, false},
         {"THROW2R", 10, 24, false},     {"MAGICS", 11, 30, false},
         {"MAGICR", 15, 30, false},      {"THROWPOTIONS", 11, 30, false},
         {"THROWPOTIONR", 9, 30, false}, {"DEATH", 20, 30, false},
         {"HITREACT", 11, 30, false},    {"STUN1", 15, 30, false},
         {"SPIKEHIT", 15, 30, false},    {"WEBREACT", 15, 30, false}}};
    u32 index = 0;
    for (const Entry& entry : entries) {
        TreeSequenceInfo sequence;
        sequence.name = entry.name;
        sequence.frames = entry.frames;
        sequence.frameRate = entry.rate;
        sequence.repeats = entry.repeats;
        TrackInfo track;
        track.node = 0;
        track.flags = TrackInfo::channelBit(3);
        track.frames = {0};
        track.values = {static_cast<f32>(index)};
        sequence.tracks.push_back(track);
        sequence.trackOfNode = {0};
        tree.sequences.push_back(sequence);
        ++index;
    }
    return tree;
}

f32 playingIndex(const PlayerAnimator& animator) {
    return animator.pose().matrices()[0][3].x;
}

/** The share of its pace the action `animator` now plays leaves the body. A new action paces
 * the step after the next update, so a copy updated once more under `motion` and `deed` tells. */
f32 paceOfCurrent(const PlayerAnimator& animator, PlayerMotion motion = PlayerMotion::Stand,
                  PlayerDeed deed = PlayerDeed::None) {
    PlayerAnimator next = animator;
    next.update(motion, kTicks, kStep, deed);
    return next.moveScale();
}

TEST_CASE("player rollback reproduces ranged releases and guard boundaries from every tick",
          "[player-animation][rollback]") {
    auto tree = classTree();
    for (const std::string_view name :
         {"ATTPWRATHROW", "ATTPWRATHROWR", "DEFEND1", "DEFEND2", "DEFENDR"}) {
        TreeSequenceInfo sequence;
        sequence.name = name;
        sequence.frames = 9;
        sequence.frameRate = 24;
        tree.sequences.push_back(sequence);
    }
    for (const PlayerDeed attack :
         {PlayerDeed::Attack, PlayerDeed::StrongAttack, PlayerDeed::Defend}) {
        for (const f32 rate : {30.0f, 60.0f}) {
            CAPTURE(attack, rate);
            const auto ticks = static_cast<s32>(60.0f / rate);
            const f32 seconds = 1 / rate;
            PlayerAnimator original;
            REQUIRE(original.bind(tree, Entrance::Skip));
            original.setCharacter(0);
            original.setGuardArmor(2.5f);
            original.setAttackSpeed(true, false);
            s32 releases = 0;
            s32 defenses = 0;
            const auto input = [attack](s32 tick) {
                // Include fresh presses, held input and short releases, rather than
                // restoring only the beginning of a canned attack animation.
                return tick % 80 < 65 ? attack : PlayerDeed::None;
            };
            for (s32 tick = 0; tick < 200; ++tick) {
                CAPTURE(tick);
                const auto saved = original.checkpoint();
                REQUIRE(saved.valid());
                PlayerAnimator replayed;
                REQUIRE(replayed.bind(tree, Entrance::Skip));
                REQUIRE(replayed.restore(saved));
                REQUIRE(replayed.checkpoint() == saved);
                auto expected = original;
                for (s32 future = 0; future < 32; ++future) {
                    expected.update(PlayerMotion::Stand, ticks, seconds, input(tick + future));
                    replayed.update(PlayerMotion::Stand, ticks, seconds, input(tick + future));
                    REQUIRE(replayed.checkpoint() == expected.checkpoint());
                    CHECK(replayed.released() == expected.released());
                    CHECK(replayed.strongReleased() == expected.strongReleased());
                    CHECK(replayed.defending() == expected.defending());
                    CHECK(replayed.moveScale() == expected.moveScale());
                }
                original.update(PlayerMotion::Stand, ticks, seconds, input(tick));
                releases += original.released() || original.strongReleased() ? 1 : 0;
                defenses += original.defending() ? 1 : 0;
            }
            CHECK((attack == PlayerDeed::Defend ? defenses : releases) > 0);
        }
    }
}

TEST_CASE("player rollback retains potion latches, melee chains, reactions and death",
          "[player-animation][rollback]") {
    auto tree = classTree();
    for (const auto name : PlayerAnimator::kSequenceNames) {
        if (!tree.findSequence(name)) {
            TreeSequenceInfo sequence;
            sequence.name = name;
            sequence.frames = 6;
            sequence.frameRate = 30;
            tree.sequences.push_back(sequence);
        }
    }
    constexpr std::array kDeeds{
        PlayerDeed::Melee,       PlayerDeed::None,        PlayerDeed::MeleeSlow,
        PlayerDeed::UsePotion,   PlayerDeed::ThrowPotion, PlayerDeed::ShieldPotion,
        PlayerDeed::SuperShot,   PlayerDeed::Hammer,      PlayerDeed::Breathe,
        PlayerDeed::Flinch,      PlayerDeed::FallBack,    PlayerDeed::Webbed,
        PlayerDeed::TurboStrong, PlayerDeed::TurboFull,   PlayerDeed::Shove,
        PlayerDeed::DeathGrab,   PlayerDeed::None,        PlayerDeed::Die};
    for (const auto deed : kDeeds) {
        CAPTURE(deed);
        PlayerAnimator original;
        REQUIRE(original.bind(tree, Entrance::Skip));
        original.setCharacter(2);
        original.setMelee({MeleeRange::Swing, false, 1.5f});
        for (s32 tick = 0; tick < 90; ++tick) {
            CAPTURE(tick);
            const auto saved = original.checkpoint();
            REQUIRE(saved.valid());
            PlayerAnimator replayed;
            REQUIRE(replayed.bind(tree, Entrance::Skip));
            REQUIRE(replayed.restore(saved));
            REQUIRE(replayed.checkpoint() == saved);
            auto expected = original;
            for (s32 future = 0; future < 16; ++future) {
                const auto asked = (tick + future) % 20 < 12 ? deed : PlayerDeed::None;
                expected.update(PlayerMotion::Walk, 1, 1.0f / 60.0f, asked);
                replayed.update(PlayerMotion::Walk, 1, 1.0f / 60.0f, asked);
                REQUIRE(replayed.checkpoint() == expected.checkpoint());
            }
            original.update(PlayerMotion::Walk, 1, 1.0f / 60.0f,
                            tick % 20 < 12 ? deed : PlayerDeed::None);
        }
    }
}

TEST_CASE("player checkpoint validation is atomic and requires a trusted bound sequence",
          "[player-animation][rollback]") {
    const auto tree = classTree();
    PlayerAnimator original;
    REQUIRE(original.bind(tree, Entrance::Skip));
    original.update(PlayerMotion::Run, 1, 1.0f / 60.0f, PlayerDeed::Attack);
    const auto saved = original.checkpoint();
    PlayerAnimator unbound;
    CHECK_FALSE(unbound.restore(saved));
    auto bad = saved;
    bad.animation.sequence = static_cast<u32>(tree.sequences.size());
    CHECK_FALSE(original.restore(bad));
    bad = saved;
    bad.action = Action::Start;
    CHECK_FALSE(original.restore(bad));
    bad = saved;
    bad.phaseSeconds = std::numeric_limits<f64>::infinity();
    CHECK_FALSE(original.restore(bad));
    bad = saved;
    bad.chain = -1;
    CHECK_FALSE(original.restore(bad));
    bad = saved;
    bad.melee.range = static_cast<MeleeRange>(255);
    CHECK_FALSE(original.restore(bad));
    bad = saved;
    bad.paceAction = static_cast<Action>(255);
    CHECK_FALSE(original.restore(bad));
    CHECK(original.checkpoint() == saved);
}

TEST_CASE("player visual poses interpolate subframes without moving gameplay joints",
          "[player-animation][presentation]") {
    auto tree = classTree();
    auto& track = tree.sequences[0].tracks[0];
    track.frames = {0, 59};
    track.values = {0, 59};
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, 1, 1.0f / 60.0f);
    REQUIRE(animator.player().frame() == 0.5f);
    REQUIRE(playingIndex(animator) == Approx(0.5f));
    TreePose visual;
    for (const f32 alpha : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
        CAPTURE(alpha);
        animator.evaluatePresentation(visual, alpha);
        CHECK(visual.matrices()[0][3].x == Approx(alpha * 0.5f));
        CHECK(playingIndex(animator) == Approx(0.5f));
        CHECK(animator.player().frame() == 0.5f);
        CHECK(animator.action() == Action::Ready);
    }
    animator.update(PlayerMotion::Stand, 1, 1.0f / 60.0f);
    animator.evaluatePresentation(visual, 0.5f);
    CHECK(visual.matrices()[0][3].x == Approx(0.75f));

    // A reaction takes an early return in update. It must start a new visual interval,
    // not blend the old stance through the incoming sequence as render alpha changes.
    animator.update(PlayerMotion::Stand, 1, 1.0f / 60.0f, PlayerDeed::Die);
    REQUIRE(animator.action() == Action::Death);
    animator.evaluatePresentation(visual, 0.0f);
    const f32 beginning = visual.matrices()[0][3].x;
    animator.evaluatePresentation(visual, 1.0f);
    CHECK(visual.matrices()[0][3].x == beginning);
    animator.unbind();
    animator.evaluatePresentation(visual);
    CHECK_FALSE(visual.posed());
}

TEST_CASE("critter block requests classify heavy attacks and their recoveries only",
          "[player-animation][critter-block]") {
    // PlayerAttackType followed by PlayerAttacking(level 1), grouped independently
    // by retail sequence names so enum ordering cannot silently widen the query.
    const std::array provoking{
        "ATTSTART",    "ATTSLOW1",  "ATTSLOW1R", "ATTPWRACLOSE", "ATTPWRACLOSER", "ATTPWRAMED",
        "ATTPWRAMEDR", "ATT360",    "ATT360R",   "ATTPWRATHROW", "ATTPWRATHROWR", "ATTPWRB",
        "ATTPWRC",     "ATTFIREL",  "ATTFIRELR", "ATTFIRER",     "ATTFIRERR",     "SSHOT1",
        "SSHOT2",      "SSHOTR",    "ATTCHOP",   "ATTCHOPR",     "ATTBREATHE",    "ATTBREATHER",
        "COMBOACT1",   "COMBOACT2", "COMBOACT3", "COMBOWAR1",    "COMBOWAR2",     "COMBOWAR3",
        "COMBOVAL",    "COMBOWIZ",  "COMBOARC",  "COMBODWF1",    "COMBODWF2",     "COMBODWF3",
        "COMBOKNI",    "COMBOSOR",  "COMBOJES"};
    for (usize i = 0; i < PlayerAnimator::kActionCount; ++i) {
        const auto action = static_cast<Action>(i);
        const auto name = PlayerAnimator::kSequenceNames[i];
        CAPTURE(name);
        const bool expected = std::ranges::find(provoking, name) != provoking.end();
        CHECK(PlayerAnimator::isBlockableAttack(action) == expected);
    }
}

TEST_CASE("extra presentation samples never change projectile release or potion timing",
          "[player-animation][presentation]") {
    const auto tree = classTree();
    for (const auto deed : {PlayerDeed::Attack, PlayerDeed::UsePotion}) {
        CAPTURE(deed);
        PlayerAnimator native;
        PlayerAnimator rendered;
        REQUIRE(native.bind(tree, Entrance::Skip));
        REQUIRE(rendered.bind(tree, Entrance::Skip));
        TreePose visual;
        s32 events = 0;
        for (s32 tick = 0; tick < 180; ++tick) {
            native.update(PlayerMotion::Stand, 1, 1.0f / 60.0f, deed);
            rendered.update(PlayerMotion::Stand, 1, 1.0f / 60.0f, deed);
            for (const f32 alpha : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
                rendered.evaluatePresentation(visual, alpha);
            }
            CHECK(rendered.action() == native.action());
            CHECK(rendered.player().frame() == native.player().frame());
            CHECK(rendered.released() == native.released());
            CHECK(rendered.potionUsed() == native.potionUsed());
            CHECK(playingIndex(rendered) == playingIndex(native));
            events += native.released() || native.potionUsed() ? 1 : 0;
        }
        CHECK(events > 0);
    }
}

TEST_CASE("attack invulnerability follows turbo and combo animations through recovery",
          "[player-animation][attack-invulnerability]") {
    TreeInfo tree;
    tree.name = "WAR";
    tree.nodes.emplace_back();
    for (const auto name : PlayerAnimator::kSequenceNames) {
        TreeSequenceInfo sequence;
        sequence.name = name;
        sequence.frames = 6;
        sequence.frameRate = 30;
        tree.sequences.push_back(sequence);
    }
    struct Case {
        PlayerDeed deed;
        Action action;
        bool protectedAttack;
    };
    const std::array cases{Case{PlayerDeed::TurboFull, Action::TurboFull, true},
                           Case{PlayerDeed::TurboStrong, Action::TurboStrong, true},
                           Case{PlayerDeed::Combo, Action::ComboAct1, true},
                           Case{PlayerDeed::ComboHeld, Action::ComboWar1, true},
                           Case{PlayerDeed::SuperShot, Action::SpecialShot, true},
                           Case{PlayerDeed::Hammer, Action::Hammer, true},
                           Case{PlayerDeed::Breathe, Action::Breathe, true},
                           Case{PlayerDeed::StrongAttack, Action::StrongThrow, false},
                           Case{PlayerDeed::Shove, Action::Shove, false},
                           Case{PlayerDeed::FireLeft, Action::FireLeft, false},
                           Case{PlayerDeed::FireRight, Action::FireRight, false},
                           Case{PlayerDeed::UsePotion, Action::UsePotion, false}};
    // player_can_be_damaged + PlayerAttackType: the >=11 attack groups, not every
    // action which locks input. In particular ordinary strong throws remain vulnerable.
    for (const auto& entry : cases) {
        CAPTURE(entry.action);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.setCombo(0, false);
        CHECK_FALSE(animator.damageProtected());
        animator.update(PlayerMotion::Stand, kTicks, kStep, entry.deed);
        REQUIRE(animator.action() == entry.action);
        s32 frames = 0;
        while (animator.action() != Action::Ready && frames < 100) {
            CHECK(animator.damageProtected() == entry.protectedAttack);
            animator.update(PlayerMotion::Stand, kTicks, kStep);
            ++frames;
        }
        REQUIRE(frames > 0);
        REQUIRE(animator.action() == Action::Ready);
        CHECK_FALSE(animator.damageProtected());
    }
}

TEST_CASE("super shots repeat their firing cycle and interruptions never release a shot",
          "[game][items][player-animation]") {
    auto tree = classTree();
    for (const auto* name : {"SSHOT1", "SSHOT2", "SSHOTR"}) {
        TreeSequenceInfo sequence;
        sequence.name = name;
        sequence.frames = 6;
        sequence.frameRate = 30;
        tree.sequences.push_back(sequence);
    }
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, 2, kStep, PlayerDeed::SuperShot);
    CHECK(animator.action() == Action::SpecialShot);
    CHECK_FALSE(animator.turboBegan());
    CHECK_FALSE(animator.superReleased());
    SECTION("holding fires every completed cycle; release recovers") {
        s32 shots = 0;
        for (s32 i = 0; i < 30; ++i) {
            animator.update(PlayerMotion::Stand, 2, kStep, PlayerDeed::SuperShot);
            shots += animator.superReleased() ? 1 : 0;
            CHECK_FALSE(animator.released());
            CHECK_FALSE(animator.legendReleased());
        }
        CHECK(shots >= 3);
        for (s32 i = 0; i < 30; ++i) {
            animator.update(PlayerMotion::Stand, 2, kStep);
        }
        CHECK(animator.action() == Action::Ready);
    }
    SECTION("damage cancels windup") {
        animator.update(PlayerMotion::Stand, 2, kStep, PlayerDeed::Flinch);
        CHECK(animator.action() == Action::HitReact);
        CHECK_FALSE(animator.superReleased());
    }
    SECTION("death cancels even on a finishing frame") {
        animator.update(PlayerMotion::Stand, 60, 1, PlayerDeed::Die);
        CHECK_FALSE(animator.superReleased());
    }
}

TEST_CASE("rapid fire speeds throwing but not arrival or idle", "[game][items][player-animation]") {
    const auto tree = classTree();
    PlayerAnimator normal;
    PlayerAnimator rapid;
    REQUIRE(normal.bind(tree, Entrance::Skip));
    REQUIRE(rapid.bind(tree, Entrance::Skip));
    rapid.setAttackSpeed(true, false);
    s32 normalShots = 0;
    s32 rapidShots = 0;
    for (s32 i = 0; i < 180; ++i) {
        normal.update(PlayerMotion::Stand, 2, kStep, PlayerDeed::Attack);
        rapid.update(PlayerMotion::Stand, 2, kStep, PlayerDeed::Attack);
        normalShots += normal.released() ? 1 : 0;
        rapidShots += rapid.released() ? 1 : 0;
    }
    CHECK(rapidShots > normalShots);
    REQUIRE(normal.bind(tree));
    REQUIRE(rapid.bind(tree));
    rapid.setAttackSpeed(true, false);
    for (s32 i = 0; i < 10; ++i) {
        normal.update(PlayerMotion::Stand, 2, kStep);
        rapid.update(PlayerMotion::Stand, 2, kStep);
        CHECK(normal.player().frame() == rapid.player().frame());
    }
}

s32 stepsUntil(PlayerAnimator& animator, PlayerMotion motion, Action wanted, s32 limit) {
    s32 steps = 0;
    while (animator.action() != wanted && steps < limit) {
        animator.update(motion, kTicks, kStep);
        ++steps;
    }
    return steps;
}

s32 stepsUntilAttack(PlayerAnimator& animator, Action wanted, s32 limit) {
    s32 steps = 0;
    while (animator.action() != wanted && steps < limit) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, true);
        ++steps;
    }
    return steps;
}

TEST_CASE("spike hits interrupt an attack with their own animation then release control",
          "[game][players][animation][player-impact]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
    REQUIRE(animator.action() == Action::Throw);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Spike);
    REQUIRE(animator.action() == Action::SpikeHit);
    REQUIRE(playingIndex(animator) == 20); // native names[129] is HITREACT, not SPIKEHIT
    REQUIRE(animator.reacting());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::Spike) == 0);
    REQUIRE_FALSE(animator.released());
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
    REQUIRE(animator.action() == Action::SpikeHit);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 60) < 60);
    REQUIRE_FALSE(animator.reacting());
}

TEST_CASE("sticky contacts use WEBREACT without restarting the reaction every frame",
          "[game][players][animation][player-impact][wraith]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Webbed);
    REQUIRE(animator.action() == Action::WebReact);
    REQUIRE(animator.reacting());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::Webbed) == Approx(0.4f));
    REQUIRE_FALSE(animator.released());
    for (s32 i = 0; i < 120; ++i) {
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Webbed);
        REQUIRE(animator.action() == Action::WebReact);
        REQUIRE(animator.moveScale() == Approx(0.4f));
    }
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 60) < 60);
    REQUIRE_FALSE(animator.reacting());
}

TEST_CASE("a held attack winds up, lets go and recovers, over and over",
          "[game][players][animation]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    REQUIRE_FALSE(animator.throwing());
    REQUIRE(animator.moveScale() == 1.0f);
    // The attack cuts into the stance at once.
    animator.update(PlayerMotion::Stand, kTicks, kStep, true);
    REQUIRE(animator.action() == Action::Throw);
    REQUIRE(animator.throwing());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Stand, PlayerDeed::Attack) == 0.0f);
    REQUIRE_FALSE(animator.released());
    // From its second frame (at twenty-four a second) the wind-up gives way to the release.
    s32 steps = 0;
    while (animator.action() == Action::Throw && steps < 20) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, true);
        ++steps;
    }
    REQUIRE(animator.action() == Action::ThrowRelease);
    REQUIRE(steps >= 3);
    REQUIRE(steps <= 4);
    // The release runs out its three frames; its end is the moment the weapon flies, once.
    s32 releases = 0;
    steps = 0;
    while (animator.action() == Action::ThrowRelease && steps < 20) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, true);
        releases += animator.released() ? 1 : 0;
        ++steps;
    }
    REQUIRE(animator.action() == Action::ThrowRecover);
    REQUIRE(releases == 1);
    REQUIRE(animator.recovering());
    REQUIRE(animator.attackSeconds() > 0.15f);
    REQUIRE(animator.attackSeconds() < 0.4f);
    animator.update(PlayerMotion::Stand, kTicks, kStep, true);
    REQUIRE_FALSE(animator.released());
    // Still held, the recovery leads into the next throw; the stick moves nothing meanwhile.
    REQUIRE(stepsUntilAttack(animator, Action::Throw, 40) > 5);
    REQUIRE_FALSE(animator.recovering());
    // Let go mid-throw, the throw still plays out, then the body eases back to its stance.
    while (animator.throwing() && steps < 200) {
        animator.update(PlayerMotion::Run, kTicks, kStep, false);
        REQUIRE((animator.action() == Action::Ready || animator.throwing() ||
                 animator.action() == Action::Run1));
        ++steps;
    }
    REQUIRE_FALSE(animator.throwing());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run) == 1.0f);
}

TEST_CASE("native class trees retain quick throw cadence independently of update rate",
          "[game][players][animation][alpha-fire-cadence][assets]") {
    struct ClassCadence {
        const char* code;
        s32 frames;
    };
    // DoPlayerAction's P_THROWQ cuts the wind-up from frame 2, then finishes
    // THROW1 and THROW1R. CalcAnimInfo rounds rates below 30 and finishes at
    // numframes-0.5; InitAnim starts each new sequence without leftover time.
    // MBEndFrame 800B6ED8 waits at least 34 ms between game updates; pbPulseTime
    // supplies a 60 Hz clock, not 60 action dispatches per second. Preserve the
    // nominal two-tick phase boundaries without reducing presentation updates.
    const std::array<ClassCadence, 8> classes{{{"WAR", 13},
                                               {"VAL", 11},
                                               {"WIZ", 10},
                                               {"ARC", 9},
                                               {"DWF", 13},
                                               {"KNI", 13},
                                               {"SOR", 10},
                                               {"JES", 8}}};
    for (const auto& character : classes) {
        const auto path =
            test::assetOrSkip(std::string("PLAYERS/") + character.code + "/ANIM/ANIM.PS2");
        AnimationSet actions;
        REQUIRE(actions.load(path.parent_path()));
        const auto found = actions.find(character.code);
        REQUIRE(found);
        std::array<s32, 2> periods{};
        for (usize rate = 0; rate < periods.size(); ++rate) {
            const s32 hz = rate == 0 ? 30 : 60;
            PlayerAnimator animator;
            REQUIRE(animator.bind(actions.tree(*found), Entrance::Skip));
            s32 previous = -1;
            s32 shots = 0;
            for (s32 frame = 0; frame < hz * 10 && shots < 10; ++frame) {
                animator.update(PlayerMotion::Stand, 60 / hz, 1.0f / static_cast<f32>(hz),
                                PlayerDeed::Attack);
                if (!animator.released()) {
                    continue;
                }
                CAPTURE(character.code, hz, frame, shots);
                CHECK(animator.action() == Action::ThrowRecover);
                if (previous >= 0) {
                    const s32 period = frame - previous;
                    if (periods[rate] == 0) {
                        periods[rate] = period;
                    }
                    CHECK(period == periods[rate]);
                    CHECK(period * 30 == character.frames * hz);
                }
                previous = frame;
                ++shots;
            }
            CAPTURE(character.code, hz, periods[rate]);
            REQUIRE(shots == 10);
            // Releasing the button during recovery must not begin another shot.
            for (s32 frame = 0; frame < hz; ++frame) {
                animator.update(PlayerMotion::Stand, 60 / hz, 1.0f / static_cast<f32>(hz));
                CHECK_FALSE(animator.released());
            }
            CHECK(animator.action() == Action::Ready);
        }
    }
}

TEST_CASE("a potion is raised, then released once, however long its button is held",
          "[game][players][animation]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::UsePotion);
    REQUIRE(animator.action() == Action::UsePotion);
    REQUIRE(animator.conjuring());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::UsePotion) == 0.0f);
    s32 used = 0;
    s32 steps = 0;
    while (animator.conjuring() && steps < 120) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::UsePotion);
        used += animator.potionUsed() ? 1 : 0;
        REQUIRE_FALSE(animator.potionThrown());
        ++steps;
    }
    REQUIRE(used == 1);
    REQUIRE(steps > 20); // eleven frames up and fifteen down
    REQUIRE(animator.action() == Action::Ready);
    // Thrown, it is the other pair of sequences and the other moment.
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::None);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ThrowPotion);
    REQUIRE(animator.action() == Action::ThrowPotion);
    s32 thrown = 0;
    steps = 0;
    while (animator.conjuring() && steps < 120) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::None);
        thrown += animator.potionThrown() ? 1 : 0;
        ++steps;
    }
    REQUIRE(thrown == 1);
    REQUIRE_FALSE(animator.throwing());
}

TEST_CASE("potion throw strength counts held wind-up ticks and stops at release",
          "[game][players][animation][potion-throw]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ThrowPotion);
    REQUIRE(animator.potionThrowTicks() == 0);
    for (s32 frame = 0; frame < 4; ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ThrowPotion);
    }
    REQUIRE(animator.potionThrowTicks() == 8);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::None);
    for (s32 frame = 0; frame < 60 && !animator.potionThrown(); ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ThrowPotion);
    }
    REQUIRE(animator.potionThrown());
    REQUIRE(animator.potionThrowTicks() == 8); // a second press cannot resume this throw's charge
    for (s32 frame = 0; frame < 60; ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::None);
    }
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ThrowPotion);
    REQUIRE(animator.potionThrowTicks() == 0);
    s32 held = 0;
    for (s32 frame = 0; frame < 60 && !animator.potionThrown(); ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ThrowPotion);
        held += kTicks;
    }
    REQUIRE(animator.potionThrown());
    REQUIRE(animator.potionThrowTicks() == held);
    REQUIRE(held > 8);
    animator.unbind();
    REQUIRE(animator.potionThrowTicks() == 0);
}

TEST_CASE("an attack from the first half of a walk or run takes the moving wind-up",
          "[game][players][animation]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Run, kTicks, kStep);
    REQUIRE(animator.action() == Action::Run1);
    animator.update(PlayerMotion::Run, kTicks, kStep, true);
    REQUIRE(animator.action() == Action::ThrowMoving);
    s32 steps = 0;
    while (animator.action() != Action::ThrowMovingRecover && steps < 40) {
        animator.update(PlayerMotion::Run, kTicks, kStep, true);
        ++steps;
    }
    REQUIRE(animator.action() == Action::ThrowMovingRecover);
    // A class without the throw's sequences does not throw.
    TreeInfo bare = classTree();
    std::erase_if(bare.sequences,
                  [](const TreeSequenceInfo& s) { return s.name.starts_with("THROW"); });
    PlayerAnimator plain;
    REQUIRE(plain.bind(bare, Entrance::Skip));
    plain.update(PlayerMotion::Stand, kTicks, kStep, true);
    REQUIRE(plain.action() == Action::Ready);
}

TEST_CASE("the stick's magnitude picks standing, walking or running",
          "[game][players][animation]") {
    REQUIRE(PlayerAnimator::motionFor(0.0f) == PlayerMotion::Stand);
    REQUIRE(PlayerAnimator::motionFor(0.3f) == PlayerMotion::Walk);
    REQUIRE(PlayerAnimator::motionFor(0.75f) == PlayerMotion::Walk);
    REQUIRE(PlayerAnimator::motionFor(0.76f) == PlayerMotion::Run);
}

TEST_CASE("a character plays its entrance, settles into its stance and walks in two halves",
          "[game][players][animation]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE_FALSE(animator.bound());
    REQUIRE(animator.bind(tree));
    REQUIRE(animator.bound());
    REQUIRE(animator.action() == Action::Ready);
    REQUIRE(animator.sequenceOf(Action::Start) == 4);
    REQUIRE(animator.entering());
    REQUIRE(animator.moveScale() == 0);

    // The entrance cuts in at once and, asked to walk, plays out first.
    animator.update(PlayerMotion::Walk, kTicks, kStep);
    REQUIRE(animator.action() == Action::Start);
    REQUIRE(playingIndex(animator) == 4.0f);
    REQUIRE(animator.entering());
    REQUIRE(animator.moveScale() == 0);
    const s32 untilWalk = stepsUntil(animator, PlayerMotion::Walk, Action::Walk1, 200);
    REQUIRE(untilWalk == 60);
    REQUIRE_FALSE(animator.entering());
    REQUIRE(animator.moveScale() == 0); // the entrance's, current as this update began
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Walk) == 1);
    REQUIRE(playingIndex(animator) == 5.0f);

    // The walk's halves take turns as each cycle ends, each end a foot coming down.
    REQUIRE(animator.footfall() == PlayerAnimator::Foot::None);
    REQUIRE(stepsUntil(animator, PlayerMotion::Walk, Action::Walk2, 50) == 12);
    REQUIRE(animator.footfall() == PlayerAnimator::Foot::First);
    REQUIRE(stepsUntil(animator, PlayerMotion::Walk, Action::Walk1, 50) == 11);
    REQUIRE(animator.footfall() == PlayerAnimator::Foot::Second);
    animator.update(PlayerMotion::Walk, kTicks, kStep);
    REQUIRE(animator.footfall() == PlayerAnimator::Foot::None);

    // Letting go finishes the half cycle (a frame in already), then eases back into the
    // stance over two ticks, including InitAnim's initial one-tick credit.
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE(animator.action() == Action::Walk1);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 50) == 10);
    REQUIRE(animator.footfall() == PlayerAnimator::Foot::First); // the stride ends on a step
    REQUIRE(animator.player().transitioning());
    REQUIRE(playingIndex(animator) == Approx(2.5f)); // first sample is already halfway blended
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE(playingIndex(animator) == Approx(0.0f));
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE_FALSE(animator.player().transitioning());
    REQUIRE(playingIndex(animator) == 0.0f);

    // Running alternates the same way and pushing the stick cuts the stance short at once.
    animator.update(PlayerMotion::Run, kTicks, kStep);
    REQUIRE(animator.action() == Action::Run1);
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run2, 50) == 10);
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 50) == 10);
}

TEST_CASE("standing still long enough brings the fidgets and moving ends them",
          "[game][players][animation]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE(animator.action() == Action::Ready);
    // A minute of standing (1800 ticks), then the fidget waits for the stance loop to end.
    for (s32 i = 0; i < 900; ++i) {
        animator.update(PlayerMotion::Stand, kTicks, kStep);
    }
    REQUIRE(animator.action() == Action::Ready);
    REQUIRE(animator.stillTicks() > PlayerAnimator::kFidgetTicks);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Idle1, 61) <= 60);
    // The fidget (150 frames at twenty a second) plays out, then the stance returns and the
    // second timer starts.
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 300) == 225);
    REQUIRE(animator.stillTicks() == 0);
    REQUIRE(animator.fidgetTicks() >= 1);
    // Twenty seconds later the second fidget comes, and loops.
    for (s32 i = 0; i < 300; ++i) {
        animator.update(PlayerMotion::Stand, kTicks, kStep);
    }
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Idle2, 61) <= 60);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Idle2Loop, 100) == 71);
    for (s32 i = 0; i < 200; ++i) {
        animator.update(PlayerMotion::Stand, kTicks, kStep);
    }
    REQUIRE(animator.action() == Action::Idle2Loop);
    // Moving cuts the fidget short and clears the timers.
    animator.update(PlayerMotion::Walk, kTicks, kStep);
    REQUIRE(animator.action() == Action::Walk1);
    REQUIRE(animator.stillTicks() == 0);
    REQUIRE(animator.fidgetTicks() == 0);

    // Without a stance the tree cannot be bound; a missing half falls back to the stance.
    TreeInfo bare = classTree();
    bare.sequences[0].name = "OTHER";
    REQUIRE_FALSE(animator.bind(bare));
    REQUIRE_FALSE(animator.bound());
    TreeInfo noHalf = classTree();
    noHalf.sequences[6].name = "OTHER";
    REQUIRE(animator.bind(noHalf));
    REQUIRE(animator.sequenceOf(Action::Walk2) == 0);
}

TEST_CASE("a character that dies falls once and stays down, whatever is asked of it",
          "[game][players][animation]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    // Even out of a throw about to leave the hand, which then never flies.
    REQUIRE(stepsUntilAttack(animator, Action::ThrowRelease, 200) < 200);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Die);
    REQUIRE(animator.action() == Action::Death);
    REQUIRE(animator.dying());
    REQUIRE_FALSE(animator.dead());
    REQUIRE_FALSE(animator.released());
    s32 steps = 0;
    while (!animator.dead() && steps < 400) {
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
        REQUIRE(animator.action() == Action::Death);
        REQUIRE_FALSE(animator.released());
        ++steps;
    }
    REQUIRE(animator.dead());
    REQUIRE(steps >= 15); // twenty frames at the sequence's pace, not at once
    animator.update(PlayerMotion::Run, kTicks, kStep);
    REQUIRE(animator.action() == Action::Death);
    // Bound again, it stands.
    REQUIRE(animator.bind(tree, Entrance::Skip));
    REQUIRE_FALSE(animator.dead());
    REQUIRE(animator.action() == Action::Ready);
}

TEST_CASE("struck, a character flinches or reels where it stands and then carries on",
          "[game][players][animation]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 10) < 10);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Flinch);
    REQUIRE(animator.action() == Action::HitReact);
    REQUIRE(animator.reacting());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run) == 0.0f);
    // Struck again meanwhile it is not set reeling anew, and nothing else is heeded.
    const f32 frame = animator.player().frame();
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Reel);
    REQUIRE(animator.action() == Action::HitReact);
    REQUIRE(animator.player().frame() > frame);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
    REQUIRE(animator.action() == Action::HitReact);
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 60) < 60);
    REQUIRE_FALSE(animator.reacting());
    // A run covers 1.3 of the character's pace (AnimAction's per-action move scale).
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run) == PlayerAnimator::kRunPace);
    REQUIRE(PlayerAnimator::kRunPace == Approx(1.3f));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Reel);
    REQUIRE(animator.action() == Action::Stun);
    // A throw it cuts into never leaves the hand.
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 60) < 60);
    REQUIRE(stepsUntilAttack(animator, Action::ThrowRelease, 200) < 200);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Flinch);
    REQUIRE(animator.action() == Action::HitReact);
    REQUIRE_FALSE(animator.released());
}

TEST_CASE("a turbo move cuts in, plays through unheeding, and is known as it begins",
          "[game][players][animation]") {
    TreeInfo tree = classTree();
    const auto add = [&tree](const char* name, s32 frames) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = frames;
        tree.sequences.push_back(sequence);
    };
    add("ATTPWRB", 12);
    add("ATTPWRC", 12);
    add("SHOVE", 8);
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    REQUIRE_FALSE(animator.canBegin(PlayerDeed::Attack));
    REQUIRE(animator.canBegin(PlayerDeed::TurboFull));
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 10) < 10);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::TurboStrong);
    REQUIRE(animator.action() == Action::TurboStrong);
    REQUIRE(animator.turboBegan());
    REQUIRE(animator.turboing());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run) == 0.0f);
    REQUIRE_FALSE(animator.canBegin(PlayerDeed::Shove)); // one at a time
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::TurboFull);
    REQUIRE(animator.action() == Action::TurboStrong);
    REQUIRE_FALSE(animator.turboBegan()); // only the tick it began
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
    REQUIRE(animator.action() == Action::TurboStrong);
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 60) < 60);
    REQUIRE_FALSE(animator.turboing());
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Shove);
    REQUIRE(animator.action() == Action::Shove);
    // A hit cuts even into that.
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Flinch);
    REQUIRE(animator.action() == Action::HitReact);
    // A class without the sequence does not do the move.
    const TreeInfo plain = classTree();
    PlayerAnimator other;
    REQUIRE(other.bind(plain, Entrance::Skip));
    REQUIRE_FALSE(other.canBegin(PlayerDeed::TurboFull));
    other.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::TurboFull);
    REQUIRE(other.action() != Action::TurboFull);
    REQUIRE_FALSE(other.turboBegan());
}

TEST_CASE("full turbos turn a quarter while Spell Storm locks its facing after frame eleven",
          "[game][players][animation][alpha-turbo-turn]") {
    TreeInfo tree = classTree();
    for (const char* name : {"ATTPWRB", "ATTPWRC"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 60;
        sequence.frameRate = 30;
        tree.sequences.push_back(sequence);
    }
    for (const s32 character : {0, 1, 2, 3, 4, 5, 6, 7}) {
        for (const auto deed : {PlayerDeed::TurboStrong, PlayerDeed::TurboFull}) {
            CAPTURE(character, deed);
            PlayerAnimator animator;
            REQUIRE(animator.bind(tree, Entrance::Skip));
            animator.setCharacter(character);
            animator.update(PlayerMotion::Stand, kTicks, kStep, deed);
            REQUIRE(animator.action() == PlayerAnimator::turboActionOf(deed));
            bool atEleven = false;
            bool pastEleven = false;
            for (s32 step = 0; step < 24; ++step) {
                const f32 frame = animator.player().frame();
                atEleven = atEleven || frame == 11;
                pastEleven = pastEleven || frame > 11;
                f32 expected = deed == PlayerDeed::TurboStrong ? 1.0f : 0.25f;
                if (deed == PlayerDeed::TurboFull && character == 6 && frame > 11) {
                    expected = 0;
                }
                CHECK(animator.turnScale() == expected);
                CHECK(paceOfCurrent(animator) == 0);
                animator.update(PlayerMotion::Stand, kTicks, kStep);
            }
            CHECK(atEleven);
            CHECK(pastEleven);
        }
    }
}

TEST_CASE("a guard press completes its raise block and recovery after the button is released",
          "[game][players][animation][native-guard]") {
    TreeInfo tree = classTree();
    for (const char* name : {"DEFEND1", "DEFEND2", "DEFENDR"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 6;
        sequence.repeats = false;
        tree.sequences.push_back(sequence);
    }
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Defend);
    REQUIRE(animator.action() == Action::DefendRaise);
    REQUIRE_FALSE(animator.defending());

    // DoPlayerAction 800AC2A8..800AC2C0: DEFEND1 selects DEFEND2 with
    // mode 1, then DEFEND2 selects DEFENDR. Releasing does not cancel either.
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE(animator.action() == Action::DefendRaise);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Defend, 30) < 30);
    REQUIRE(animator.defending());
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE(animator.action() == Action::Defend);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::DefendLower, 30) < 30);
    REQUIRE_FALSE(animator.defending());
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 30) < 30);
    REQUIRE_FALSE(animator.guarding());
}

TEST_CASE("a guard completes once and remains interruptible by a turbo or charge",
          "[game][players][animation][native-guard]") {
    TreeInfo tree = classTree();
    const auto add = [&tree](const char* name, s32 frames) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = frames;
        tree.sequences.push_back(sequence);
    };
    add("DEFEND1", 6);
    add("DEFEND2", 20);
    add("DEFENDR", 6);
    add("ATTPWRB", 12);
    add("SHOVE", 8);
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Defend);
    REQUIRE(animator.action() == Action::DefendRaise);
    REQUIRE(animator.guarding());
    REQUIRE_FALSE(animator.defending()); // not yet
    REQUIRE(paceOfCurrent(animator) == 0.0f);
    s32 steps = 0;
    while (animator.action() != Action::Defend && steps < 60) {
        animator.update(PlayerMotion::Stand, kTicks, kStep);
        ++steps;
    }
    REQUIRE(animator.defending());
    // A turbo attack cuts into it; afterwards the guard can come up again.
    REQUIRE(animator.canBegin(PlayerDeed::TurboStrong));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::TurboStrong);
    REQUIRE(animator.action() == Action::TurboStrong);
    REQUIRE_FALSE(animator.guarding());
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 60) < 60);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Defend);
    REQUIRE(animator.action() == Action::DefendRaise);
    // Let go, the complete gesture still plays before the stance comes back.
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE(animator.action() == Action::DefendRaise);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 60) < 60);
    REQUIRE_FALSE(animator.guarding());
    // A charge also cuts into the gesture rather than standing.
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Defend);
    REQUIRE(animator.guarding());
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Shove);
    REQUIRE(animator.shoving());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Stand, PlayerDeed::Shove) ==
            PlayerAnimator::kChargePace);
    // A class without the sequences does not guard.
    const TreeInfo plain = classTree();
    PlayerAnimator other;
    REQUIRE(other.bind(plain, Entrance::Skip));
    other.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Defend);
    REQUIRE_FALSE(other.guarding());
}

TEST_CASE("ordinary attacks wait for guard recovery but potions can interrupt the gesture",
          "[game][players][animation][native-guard]") {
    TreeInfo tree = classTree();
    for (const char* name : {"DEFEND1", "DEFEND2", "DEFENDR", "ATTPWRATHROW"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 6;
        sequence.repeats = false;
        tree.sequences.push_back(sequence);
    }
    for (const auto deed : {PlayerDeed::Attack, PlayerDeed::StrongAttack, PlayerDeed::UsePotion,
                            PlayerDeed::ThrowPotion, PlayerDeed::ShieldPotion}) {
        CAPTURE(deed);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Defend);
        animator.update(PlayerMotion::Stand, kTicks, kStep, deed);
        if (deed == PlayerDeed::Attack || deed == PlayerDeed::StrongAttack) {
            CHECK(animator.action() == Action::DefendRaise);
            CHECK_FALSE(animator.released());
            CHECK_FALSE(animator.strongReleased());
            REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::DefendLower, 30) < 30);
            animator.update(PlayerMotion::Stand, kTicks, kStep, deed);
            CHECK(animator.action() == Action::DefendLower);
        } else {
            CHECK(animator.action() ==
                  (deed == PlayerDeed::ThrowPotion ? Action::ThrowPotion : Action::UsePotion));
        }
    }
}

TEST_CASE("a fresh defend press restarts any guard phase without treating a hold as a press",
          "[game][players][animation][native-guard]") {
    TreeInfo tree = classTree();
    for (const char* name : {"DEFEND1", "DEFEND2", "DEFENDR"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 6;
        sequence.repeats = false;
        tree.sequences.push_back(sequence);
    }
    for (const auto phase : {Action::DefendRaise, Action::Defend, Action::DefendLower}) {
        CAPTURE(phase);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Defend);
        REQUIRE(stepsUntil(animator, PlayerMotion::Stand, phase, 30) < 30);
        animator.update(PlayerMotion::Stand, kTicks, kStep);
        REQUIRE(animator.action() == phase);
        // 800AC0C4..800AC0F0: a NEW guard request (119 >= P_USE_MAGIC)
        // resets category-1's dispatch state to READY, before the followup switch.
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Defend);
        CHECK(animator.action() == Action::DefendRaise);
        CHECK(animator.player().frame() == 0.0f);
    }
}

TEST_CASE("strong ranged attacks remain stationary through release and recovery",
          "[player-animation][alpha-combat]") {
    TreeInfo tree = classTree();
    for (const char* name : {"ATTPWRATHROW", "ATTPWRATHROWR"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 10;
        tree.sequences.push_back(sequence);
    }
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::StrongAttack);
    REQUIRE(animator.strongThrowing());
    // Unlike retail's quarter pace, the stationary heavy-throw policy also
    // holds through release and recovery, not only its initial windup.
    for (s32 frame = 0; frame < 60 && animator.strongThrowing(); ++frame) {
        CHECK(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::StrongAttack) == 0.0f);
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::StrongAttack);
    }
    CHECK_FALSE(animator.strongThrowing());
}

TEST_CASE("strafe input can take over an ordinary throw without releasing fire",
          "[player-animation][alpha-combat]") {
    TreeInfo tree = classTree();
    for (const char* name : {"STRAFE_ATKL1", "STRAFE_ATKL2"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 12;
        tree.sequences.push_back(sequence);
    }
    for (s32 phase = 0; phase < 15; ++phase) {
        CAPTURE(phase);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        for (s32 frame = 0; frame <= phase; ++frame) {
            animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
        }
        REQUIRE(animator.throwing());
        animator.setStrafe(StrafeWay::Left);
        for (s32 frame = 0; frame < 30 && !animator.strafing(); ++frame) {
            animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
        }
        CHECK(animator.strafing());
        CHECK_FALSE(animator.released());
    }
}

TEST_CASE("ending a shooting strafe releases its pending shot before a quick stationary shot",
          "[player-animation][alpha-combat]") {
    TreeInfo tree = classTree();
    for (const char* name : {"STRAFE_ATKL1", "STRAFE_ATKL2"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 24;
        sequence.frameRate = 30;
        tree.sequences.push_back(sequence);
    }
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.setStrafe(StrafeWay::Left);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
    REQUIRE(animator.strafing());
    CHECK_FALSE(animator.released());
    for (s32 frame = 0; frame < 18; ++frame) {
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
        CHECK_FALSE(animator.released());
    }
    animator.setStrafe(StrafeWay::None);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
    CHECK(animator.strafing());
    CHECK_FALSE(animator.released());
    s32 frames = 0;
    for (; frames < 30 && animator.strafing(); ++frames) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
    }
    REQUIRE_FALSE(animator.strafing());
    REQUIRE(animator.released());
    REQUIRE(animator.action() == Action::Throw);
    // The finishing strafe release is followed by the ordinary quick-fire cycle,
    // not by another full moving half-cycle (DoPlayerAction's switch(cur)).
    s32 gap = 0;
    do {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
        ++gap;
    } while (!animator.released() && gap < 24);
    CHECK(animator.released());
    CHECK(gap < 24);
}

TEST_CASE("the sorceress kiss does not release an additional ordinary heavy projectile",
          "[player-animation][alpha-combat]") {
    TreeInfo tree = classTree();
    for (const char* name : {"ATTPWRATHROW", "ATTPWRATHROWR"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 10;
        tree.sequences.push_back(sequence);
    }
    for (const s32 character : {0, 6, 14}) {
        CAPTURE(character);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.setCharacter(character);
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::StrongAttack);
        s32 shots = 0;
        for (s32 frame = 0; frame < 40 && animator.strongThrowing(); ++frame) {
            animator.update(PlayerMotion::Stand, kTicks, kStep);
            shots += animator.strongReleased() ? 1 : 0;
        }
        // Native class_type is the eight-class animation family, not the costume id.
        CHECK(shots == (character % kStartingClassCount == 6 ? 0 : 1));
    }
}

TEST_CASE("the strong throw lets the weapon go as its wind-up ends, then recovers",
          "[game][players][animation]") {
    TreeInfo tree = classTree();
    const auto add = [&tree](const char* name, s32 frames) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = frames;
        tree.sequences.push_back(sequence);
    };
    add("ATTPWRATHROW", 10);
    add("ATTPWRATHROWR", 8);
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    REQUIRE(animator.canBegin(PlayerDeed::StrongAttack));
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::StrongAttack);
    REQUIRE(animator.action() == Action::StrongThrow);
    REQUIRE(animator.turboBegan());
    REQUIRE(animator.strongThrowing());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::StrongAttack) == Approx(0.0f));
    s32 releases = 0;
    s32 steps = 0;
    while (animator.strongThrowing() && steps < 200) {
        // Wind-up and recovery, including held input.
        CHECK(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::StrongAttack) == Approx(0.0f));
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::StrongAttack);
        if (animator.strongReleased()) {
            REQUIRE(animator.action() == Action::StrongThrowRecover);
            ++releases;
        }
        ++steps;
    }
    REQUIRE(releases == 1);
    REQUIRE_FALSE(animator.strongThrowing());
    REQUIRE_FALSE(animator.released()); // not an ordinary throw
    // A class without the sequence has no strong throw.
    const TreeInfo plain = classTree();
    PlayerAnimator other;
    REQUIRE(other.bind(plain, Entrance::Skip));
    REQUIRE_FALSE(other.canBegin(PlayerDeed::StrongAttack));
}

TEST_CASE("strafing steps in two halves the way it goes, shoots as it goes, and falls can floor it",
          "[game][players][animation]") {
    TreeInfo tree = classTree();
    const auto add = [&tree](const char* name, s32 frames) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = frames;
        tree.sequences.push_back(sequence);
    };
    for (const char* name : {"STRAFE_WLKF1", "STRAFE_WLKF2", "STRAFE_WLKB1", "STRAFE_WLKB2",
                             "STRAFE_WLKL1", "STRAFE_WLKL2", "STRAFE_WLKR1", "STRAFE_WLKR2",
                             "STRAFE_ATKF1", "STRAFE_ATKF2", "STRAFE_ATKB1", "STRAFE_ATKB2",
                             "STRAFE_ATKL1", "STRAFE_ATKL2", "STRAFE_ATKR1", "STRAFE_ATKR2"}) {
        add(name, 6);
    }
    add("FALLDOWN", 8);
    add("GETUP", 8);
    add("FALLFRNT", 8);
    add("GETUP2", 8);
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.setStrafe(StrafeWay::Left);
    animator.update(PlayerMotion::Walk, kTicks, kStep);
    REQUIRE(animator.action() == Action::StrafeLeft1);
    REQUIRE(animator.strafing());
    // Strafing steps cover two thirds of the pace (AnimAction's per-action move scale).
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Walk) == PlayerAnimator::kStrafePace);
    REQUIRE(PlayerAnimator::kStrafePace == Approx(0.667f));
    REQUIRE(stepsUntil(animator, PlayerMotion::Walk, Action::StrafeLeft2, 60) < 60);
    REQUIRE(stepsUntil(animator, PlayerMotion::Walk, Action::StrafeLeft1, 60) < 60);
    // Another way is taken up at the end of the step; standing still, it stands.
    animator.setStrafe(StrafeWay::Back);
    REQUIRE(stepsUntil(animator, PlayerMotion::Walk, Action::StrafeBack1, 60) < 60);
    // An attack asked of it is made as it goes, one let fly as each half ends.
    s32 shots = 0;
    for (s32 i = 0; i < 120; ++i) {
        animator.update(PlayerMotion::Walk, kTicks, kStep, true);
        shots += animator.released() ? 1 : 0;
        REQUIRE_FALSE(animator.throwing()); // its feet are never planted for it
    }
    REQUIRE(animator.action() >= Action::StrafeShootBack1);
    REQUIRE(animator.action() <= Action::StrafeShootBack2);
    REQUIRE(animator.moveScale() == PlayerAnimator::kStrafePace); // shooting keeps the pace
    REQUIRE(shots >= 4);
    animator.setStrafe(StrafeWay::None);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 60) < 60);

    // Floored, it falls, gets up the way it fell, and heeds nothing meanwhile.
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::FallForward);
    REQUIRE(animator.action() == Action::FallForward);
    REQUIRE(animator.floored());
    REQUIRE(animator.reacting());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run) == 0.0f);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::FallBack); // not felled again
    REQUIRE(animator.action() == Action::FallForward);
    REQUIRE(stepsUntilAttack(animator, Action::GetUpForward, 120) < 120);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 120) < 120);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::FallBack);
    REQUIRE(animator.action() == Action::FallBack);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::GetUpBack, 120) < 120);
}

TEST_CASE("a single attack press interrupts either half of every walking strafe",
          "[game][players][animation][strafe-press]") {
    TreeInfo tree = classTree();
    for (auto i = static_cast<usize>(Action::StrafeForward1);
         i <= static_cast<usize>(Action::StrafeShootRight2); ++i) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = PlayerAnimator::kSequenceNames[i];
        sequence.frames = 12;
        tree.sequences.push_back(sequence);
    }
    for (const StrafeWay way :
         {StrafeWay::Forward, StrafeWay::Back, StrafeWay::Left, StrafeWay::Right}) {
        for (s32 phase = 0; phase < 30; ++phase) {
            PlayerAnimator animator;
            REQUIRE(animator.bind(tree, Entrance::Skip));
            animator.setStrafe(way);
            for (s32 tick = 0; tick <= phase; ++tick) {
                animator.update(PlayerMotion::Walk, kTicks, kStep);
            }
            INFO("direction " << static_cast<s32>(way) << " phase " << phase);
            animator.update(PlayerMotion::Walk, kTicks, kStep, PlayerDeed::Attack);
            REQUIRE_FALSE(animator.released());
            REQUIRE(animator.action() == PlayerAnimator::strafeStep(way, true));
            animator.update(PlayerMotion::Walk, kTicks, kStep);
            REQUIRE_FALSE(animator.released());
            for (s32 tick = 0; tick < 60 && !animator.released(); ++tick) {
                animator.update(PlayerMotion::Walk, kTicks, kStep);
            }
            REQUIRE(animator.released());
        }
    }
}

TEST_CASE("retail class animations accept lateral strafe attack taps throughout both steps",
          "[game][players][animation][strafe-press][assets]") {
    for (const char* code : {"WAR", "VAL", "WIZ", "ARC", "DWF", "KNI", "SOR", "JES"}) {
        const auto path = test::assetOrSkip(std::string("PLAYERS/") + code + "/ANIM/ANIM.PS2");
        AnimationSet actions;
        REQUIRE(actions.load(path.parent_path()));
        const auto found = actions.find(code);
        REQUIRE(found);
        for (const StrafeWay way : {StrafeWay::Left, StrafeWay::Right}) {
            for (s32 phase = 0; phase < 60; ++phase) {
                PlayerAnimator animator;
                REQUIRE(animator.bind(actions.tree(*found), Entrance::Skip));
                animator.setStrafe(way);
                for (s32 tick = 0; tick <= phase; ++tick) {
                    animator.update(PlayerMotion::Run, kTicks, kStep);
                }
                INFO(code << " direction " << static_cast<s32>(way) << " phase " << phase);
                animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
                REQUIRE_FALSE(animator.released());
                REQUIRE(animator.action() == PlayerAnimator::strafeStep(way, true));
                for (s32 tick = 0; tick < 60 && !animator.released(); ++tick) {
                    animator.update(PlayerMotion::Run, kTicks, kStep);
                }
                REQUIRE(animator.released());
            }
        }
    }
}

TEST_CASE("a whirlwind flings the body up once and it gets up after (action.c 1270)",
          "[game][players][animation]") {
    TreeInfo tree = classTree();
    for (const char* name : {"FLYUP", "GETUP"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 8;
        tree.sequences.push_back(sequence);
    }
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Whirled);
    REQUIRE(animator.action() == Action::Whirled);
    REQUIRE(animator.floored());
    REQUIRE(animator.reacting());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::Whirled) == 0.0f);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Whirled); // not restarted
    REQUIRE(animator.action() == Action::Whirled);
    REQUIRE(stepsUntilAttack(animator, Action::GetUpBack, 120) < 120);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 120) < 120);
}

TEST_CASE("a shield potion is raised with the gesture of a potion used, and told apart",
          "[game][players][animation]") {
    const TreeInfo tree = classTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    bool shielded = false;
    bool used = false;
    for (s32 i = 0; i < 200; ++i) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ShieldPotion);
        shielded = shielded || animator.potionShielded();
        used = used || animator.potionUsed();
    }
    REQUIRE(shielded);
    REQUIRE_FALSE(used);
    // One a press, as with any potion.
    s32 again = 0;
    for (s32 i = 0; i < 200; ++i) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ShieldPotion);
        again += animator.potionShielded() ? 1 : 0;
    }
    REQUIRE(again == 0);
}

TEST_CASE("a legend item is let go of with a potion's, the strong throw's or the special "
          "shot's gesture, and nothing else leaves the hand",
          "[game][players][animation]") {
    TreeInfo tree = classTree();
    const auto add = [&tree](const char* name, s32 frames) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = frames;
        sequence.repeats = false;
        tree.sequences.push_back(sequence);
    };
    add("ATTPWRATHROW", 10);
    add("ATTPWRATHROWR", 8);
    add("SSHOT1", 11);
    add("SSHOTR", 29);
    struct Gesture {
        PlayerDeed deed;
        Action windUp;
        Action recover;
    };
    const std::array<Gesture, 3> gestures{{
        {PlayerDeed::HurlLegend, Action::UsePotion, Action::UsePotionRelease},
        {PlayerDeed::ThrowLegend, Action::StrongThrow, Action::StrongThrowRecover},
        {PlayerDeed::ShootLegend, Action::SpecialShot, Action::SpecialShotRecover},
    }};
    for (const Gesture& gesture : gestures) {
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        REQUIRE(animator.canBegin(gesture.deed));
        animator.update(PlayerMotion::Run, kTicks, kStep, gesture.deed);
        REQUIRE(animator.action() == gesture.windUp);
        REQUIRE(animator.castingLegend());
        REQUIRE_FALSE(animator.turboBegan()); // the meter pays nothing
        s32 releases = 0;
        s32 steps = 0;
        while (animator.castingLegend() && steps < 200) {
            animator.update(PlayerMotion::Run, kTicks, kStep);
            REQUIRE_FALSE(animator.potionUsed());
            REQUIRE_FALSE(animator.potionShielded());
            REQUIRE_FALSE(animator.strongReleased());
            REQUIRE_FALSE(animator.released());
            if (animator.legendReleased()) {
                REQUIRE(animator.action() == gesture.recover);
                ++releases;
            }
            ++steps;
        }
        REQUIRE(releases == 1);
        REQUIRE(steps < 200);
        REQUIRE_FALSE(animator.conjuring());
        REQUIRE_FALSE(animator.turboing());
    }
    // A class without the special shot has no gesture for it, and a body in the middle of
    // something waits.
    const TreeInfo plain = classTree();
    PlayerAnimator other;
    REQUIRE(other.bind(plain, Entrance::Skip));
    REQUIRE_FALSE(other.canBegin(PlayerDeed::ShootLegend));
    REQUIRE(other.canBegin(PlayerDeed::HurlLegend));
    other.update(PlayerMotion::Stand, kTicks, kStep, true);
    REQUIRE(other.throwing());
    REQUIRE_FALSE(other.canBegin(PlayerDeed::HurlLegend));
}

/** The class sequences, three quick swings and their recoveries (eight frames at a rate of
 * thirty), strafing forward walking and shooting (ten frames at a rate of forty-five), the turbo
 * moves, the strong throw and the special shot with its repeat. */
TreeInfo attackTree() {
    TreeInfo tree = classTree();
    const auto add = [&tree](const char* name, s32 frames, s32 rate) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = frames;
        sequence.frameRate = rate;
        sequence.repeats = false;
        tree.sequences.push_back(sequence);
    };
    for (const char* name : {"ATTQUICK1", "ATTQUICK2", "ATTQUICK3", "ATTQUICK2R", "ATTQUICK3R"}) {
        add(name, 8, 30);
    }
    for (const char* name : {"STRAFE_WLKF1", "STRAFE_WLKF2", "STRAFE_ATKF1", "STRAFE_ATKF2"}) {
        add(name, 10, 45);
    }
    add("ATTPWRB", 12, 30);
    add("ATTPWRC", 12, 30);
    add("ATTPWRATHROW", 10, 30);
    add("ATTPWRATHROWR", 8, 30);
    add("SSHOT1", 11, 30);
    add("SSHOT2", 6, 30);
    add("SSHOTR", 12, 30);
    return tree;
}

/** Steps `animator` once at sixty a second; whether the update started a sequence. */
bool startedBy(PlayerAnimator& animator, PlayerMotion motion, PlayerDeed deed) {
    const u64 before = animator.player().generation();
    animator.update(motion, 1, 1.0f / 60.0f, deed);
    return animator.player().generation() != before;
}

TEST_CASE("an attack begins only as the original's action table begins one",
          "[game][players][player-animation][attack-began]") {
    const TreeInfo tree = attackTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.setMelee({MeleeRange::Swing, false, 0});

    SECTION("the rows the original marks as an attack's start, and no others") {
        // DoPlayerAction sets act_bits bit 0 as these rows start (jumptable_80127174's cases at
        // 0x800AD56C, 0x800AD5A8, 0x800AD5F4 and 0x800AD720); no other row sets it.
        constexpr std::array<u8, 38> kBeginRows{
            32, 33, 39, 40, 41, 44, 45, 48,  49,  52,  53,  56, 57, 60, 62, 63, 64, 67, 69,
            79, 80, 82, 91, 92, 93, 94, 101, 102, 107, 108, 71, 72, 73, 74, 75, 76, 77, 78};
        s32 begins = 0;
        for (usize i = 0; i < PlayerAnimator::kActionCount; ++i) {
            CAPTURE(i, PlayerAnimator::kSequenceNames[i]);
            const bool expected =
                std::ranges::contains(kBeginRows, PlayerAnimator::kNativeActions[i]);
            CHECK(PlayerAnimator::beginsAttack(static_cast<Action>(i)) == expected);
            begins += expected ? 1 : 0;
        }
        // Rows 67, 91, 93, 101 and 102 are no action's here.
        CHECK(begins == 33);
        CHECK(PlayerAnimator::beginsAttack(Action::Spin));
        for (const Action action :
             {Action::PowerClose, Action::PowerMed, Action::PowerLow, Action::TurboStrong,
              Action::TurboFull, Action::StrongThrow, Action::Breathe}) {
            CAPTURE(action);
            CHECK_FALSE(PlayerAnimator::beginsAttack(action));
        }
        CHECK_FALSE(
            PlayerAnimator::beginsAttack(static_cast<Action>(PlayerAnimator::kActionCount)));
    }

    SECTION("a held chain begins one with each swing it enters, never with a recovery") {
        constexpr std::array kSwings{Action::Quick1, Action::Quick2, Action::Quick3};
        s32 swings = 0;
        s32 recoveries = 0;
        for (s32 tick = 0; tick < 150; ++tick) {
            CAPTURE(tick);
            // Let go of for a while, so that the swing under way recovers, then held again.
            const bool held = tick < 70 || tick >= 110;
            const bool started = startedBy(animator, PlayerMotion::Stand,
                                           held ? PlayerDeed::Melee : PlayerDeed::None);
            const bool swing = started && std::ranges::contains(kSwings, animator.action());
            CHECK(animator.attackBegan() == swing);
            swings += swing ? 1 : 0;
            recoveries += started && (animator.action() == Action::Quick2Recover ||
                                      animator.action() == Action::Quick3Recover)
                              ? 1
                              : 0;
        }
        CHECK(swings == 8);
        CHECK(recoveries == 1);
    }

    SECTION("each throw's wind-up begins one; its release and its recovery do not") {
        s32 windUps = 0;
        s32 releases = 0;
        s32 recoveries = 0;
        for (s32 tick = 0; tick < 120; ++tick) {
            CAPTURE(tick);
            const bool started = startedBy(animator, PlayerMotion::Stand, PlayerDeed::Attack);
            const Action action = animator.action();
            CHECK(animator.attackBegan() == (started && action == Action::Throw));
            windUps += started && action == Action::Throw ? 1 : 0;
            releases += started && action == Action::ThrowRelease ? 1 : 0;
            recoveries += started && action == Action::ThrowRecover ? 1 : 0;
        }
        CHECK(windUps >= 3);
        CHECK(releases >= 3);
        CHECK(recoveries >= 3);
        // From a stride's first half the moving wind-up begins one as well.
        PlayerAnimator walker;
        REQUIRE(walker.bind(tree, Entrance::Skip));
        REQUIRE(startedBy(walker, PlayerMotion::Walk, PlayerDeed::None));
        REQUIRE(walker.action() == Action::Walk1);
        CHECK_FALSE(walker.attackBegan());
        REQUIRE(startedBy(walker, PlayerMotion::Walk, PlayerDeed::Attack));
        REQUIRE(walker.action() == Action::ThrowMoving);
        CHECK(walker.attackBegan());
    }

    SECTION("each shooting strafe half begins one; a walking half does not") {
        animator.setStrafe(StrafeWay::Forward);
        constexpr std::array kShots{Action::StrafeShootForward1, Action::StrafeShootForward2};
        constexpr std::array kSteps{Action::StrafeForward1, Action::StrafeForward2};
        s32 shots = 0;
        s32 steps = 0;
        for (s32 tick = 0; tick < 300; ++tick) {
            CAPTURE(tick);
            // Shooting through some halves and walking through others, by turns.
            const PlayerDeed deed = tick % 150 < 75 ? PlayerDeed::Attack : PlayerDeed::None;
            const bool started = startedBy(animator, PlayerMotion::Walk, deed);
            const bool shot = started && std::ranges::contains(kShots, animator.action());
            CHECK(animator.attackBegan() == shot);
            shots += shot ? 1 : 0;
            steps += started && std::ranges::contains(kSteps, animator.action()) ? 1 : 0;
        }
        CHECK(shots >= 4);
        CHECK(steps >= 2);
    }

    SECTION("a held special shot begins one as it starts and as each repeat starts") {
        s32 shots = 0;
        s32 repeats = 0;
        s32 recoveries = 0;
        for (s32 tick = 0; tick < 120; ++tick) {
            CAPTURE(tick);
            const PlayerDeed deed = tick < 90 ? PlayerDeed::SuperShot : PlayerDeed::None;
            const bool started = startedBy(animator, PlayerMotion::Stand, deed);
            const Action action = animator.action();
            CHECK(animator.attackBegan() == (started && (action == Action::SpecialShot ||
                                                         action == Action::SpecialShotRepeat)));
            shots += started && action == Action::SpecialShot ? 1 : 0;
            repeats += started && action == Action::SpecialShotRepeat ? 1 : 0;
            recoveries += started && action == Action::SpecialShotRecover ? 1 : 0;
        }
        CHECK(shots == 1);
        CHECK(repeats >= 2);
        CHECK(recoveries == 1);
    }

    SECTION("the turbo moves and the strong throw begin none") {
        for (const PlayerDeed deed :
             {PlayerDeed::TurboStrong, PlayerDeed::TurboFull, PlayerDeed::StrongAttack}) {
            CAPTURE(deed);
            PlayerAnimator turbo;
            REQUIRE(turbo.bind(tree, Entrance::Skip));
            REQUIRE(startedBy(turbo, PlayerMotion::Stand, deed));
            REQUIRE(turbo.action() == PlayerAnimator::turboActionOf(deed));
            CHECK_FALSE(turbo.attackBegan());
            s32 starts = 0;
            for (s32 tick = 0; tick < 90; ++tick) {
                CAPTURE(tick);
                starts += startedBy(turbo, PlayerMotion::Stand, tick < 60 ? deed : PlayerDeed::None)
                              ? 1
                              : 0;
                CHECK_FALSE(turbo.attackBegan());
            }
            CHECK(starts >= 2);
        }
    }

    SECTION("a blow the update after a swing begins none") {
        REQUIRE(startedBy(animator, PlayerMotion::Stand, PlayerDeed::Melee));
        REQUIRE(animator.action() == Action::Quick1);
        REQUIRE(animator.attackBegan());
        REQUIRE(startedBy(animator, PlayerMotion::Stand, PlayerDeed::Flinch));
        REQUIRE(animator.action() == Action::HitReact);
        CHECK_FALSE(animator.attackBegan());
    }

    SECTION("a checkpoint carries the edge, and a restore puts it back") {
        REQUIRE(startedBy(animator, PlayerMotion::Stand, PlayerDeed::Melee));
        REQUIRE(animator.attackBegan());
        const auto began = animator.checkpoint();
        CHECK(began.attackBegan);
        PlayerAnimator restored;
        REQUIRE(restored.bind(tree, Entrance::Skip));
        REQUIRE(restored.restore(began));
        CHECK(restored.attackBegan());
        CHECK(restored.checkpoint() == began);
        auto quiet = began;
        quiet.attackBegan = false;
        CHECK(quiet != began);
        REQUIRE(restored.restore(quiet));
        CHECK_FALSE(restored.attackBegan());
    }

    SECTION("a legend item's special shot begins none; the throw after its gesture does") {
        REQUIRE(startedBy(animator, PlayerMotion::Stand, PlayerDeed::ShootLegend));
        REQUIRE(animator.action() == Action::SpecialShot);
        REQUIRE(animator.castingLegend());
        CHECK_FALSE(animator.attackBegan());
        s32 released = 0;
        for (s32 tick = 0; tick < 240 && animator.action() != Action::Throw; ++tick) {
            CAPTURE(tick);
            animator.update(PlayerMotion::Stand, 1, 1.0f / 60.0f, PlayerDeed::Attack);
            released += animator.legendReleased() ? 1 : 0;
            if (animator.action() != Action::Throw) {
                CHECK_FALSE(animator.attackBegan());
            }
        }
        REQUIRE(animator.action() == Action::Throw);
        CHECK(released == 1);
        CHECK_FALSE(animator.castingLegend());
        CHECK(animator.attackBegan());
    }

    SECTION("presentation alone and unbinding clear the edge") {
        REQUIRE(startedBy(animator, PlayerMotion::Stand, PlayerDeed::Melee));
        REQUIRE(animator.attackBegan());
        PlayerAnimator departing = animator;
        departing.advancePresentation(1.0f / 60.0f);
        CHECK_FALSE(departing.attackBegan());
        animator.unbind();
        CHECK_FALSE(animator.attackBegan());
    }
}

TEST_CASE("captured players loop GRABBED and hold their fall until released by physics",
          "[game][players][animation][yeti]") {
    TreeInfo tree = classTree();
    for (const auto& name : {"GRABBED", "FALLDOWN", "GETUP"}) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = 4;
        tree.sequences.push_back(sequence);
    }
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Grabbed);
    REQUIRE(animator.action() == Action::Grabbed);
    REQUIRE(animator.reacting());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Stand, PlayerDeed::Grabbed) == 0);
    for (s32 frame = 0; frame < 20; ++frame) {
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Grabbed);
        REQUIRE(animator.action() == Action::Grabbed);
        REQUIRE_FALSE(animator.released());
    }
    for (s32 frame = 0; frame < 20; ++frame) {
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Thrown);
        REQUIRE(animator.action() == Action::FallBack);
        REQUIRE_FALSE(animator.released());
    }
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE(animator.action() == Action::GetUpBack);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 60) < 60);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Grabbed);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Die);
    REQUIRE(animator.dying());
}

TreeInfo meleeTree() {
    TreeInfo tree = classTree();
    for (auto action = static_cast<usize>(Action::Quick1); action < PlayerAnimator::kActionCount;
         ++action) {
        TreeSequenceInfo sequence;
        sequence.name = PlayerAnimator::kSequenceNames[action];
        sequence.frames = 6;
        sequence.frameRate = 30;
        sequence.trackOfNode = {-1};
        tree.sequences.push_back(sequence);
    }
    return tree;
}

TEST_CASE("automatic contact swings do not fabricate button presses or combo counts",
          "[player-animation][melee][auto-melee]") {
    const TreeInfo tree = meleeTree();
    for (const auto deed : {PlayerDeed::AutoMelee, PlayerDeed::AutoMeleeLow}) {
        for (const s32 rate : {30, 60}) {
            CAPTURE(deed, rate);
            PlayerAnimator animator;
            REQUIRE(animator.bind(tree, Entrance::Skip));
            REQUIRE(animator.canAutoMelee());
            const s32 ticks = 60 / rate;
            const f32 seconds = 1.0f / static_cast<f32>(rate);
            animator.setMelee({MeleeRange::Swing, deed == PlayerDeed::AutoMeleeLow, 0});
            animator.update(PlayerMotion::Run, ticks, seconds, deed);
            REQUIRE(animator.action() ==
                    (deed == PlayerDeed::AutoMelee ? Action::Quick1 : Action::LowKick));
            REQUIRE(animator.meleeChain() == 0);
            REQUIRE_FALSE(animator.canAutoMelee());
            s32 contacts = 0;
            for (s32 frame = 0; frame < rate; ++frame) {
                animator.update(PlayerMotion::Stand, ticks, seconds);
                contacts += animator.meleeStruck() ? 1 : 0;
                CHECK(animator.meleeChain() == 0);
                CHECK_FALSE(animator.released());
                CHECK_FALSE(animator.strongReleased());
                CHECK_FALSE(animator.superReleased());
                CHECK(animator.itemReleased() == PlayerDeed::None);
            }
            CHECK(contacts == 1);
            CHECK(animator.action() == Action::Ready);
            CHECK(animator.canAutoMelee());
            animator.update(PlayerMotion::Run, ticks, seconds, deed);
            // A real attack pressed during the automatic swing remains a fresh edge.
            animator.update(PlayerMotion::Run, ticks, seconds, PlayerDeed::Melee);
            bool counted = false;
            for (s32 frame = 0; frame < rate && !counted; ++frame) {
                animator.update(PlayerMotion::Run, ticks, seconds, PlayerDeed::Melee);
                counted = animator.meleeChain() == 1;
            }
            CHECK(counted);
        }
    }
}

TEST_CASE("automatic melee cannot cut standing strafe arrival or ongoing actions",
          "[player-animation][melee][auto-melee]") {
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    SECTION("no movement") {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::AutoMelee);
        CHECK(animator.action() == Action::Ready);
    }
    SECTION("strafe request") {
        animator.setStrafe(StrafeWay::Forward);
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::AutoMelee);
        CHECK_FALSE(animator.meleeing());
    }
    SECTION("arrival") {
        REQUIRE(animator.bind(tree, Entrance::Play));
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::AutoMelee);
        CHECK(animator.entering());
    }
    SECTION("reaction") {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Flinch);
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::AutoMelee);
        CHECK(animator.reacting());
    }
    SECTION("throw followed by contact") {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
        REQUIRE(animator.throwing());
        CHECK_FALSE(animator.canAutoMelee());
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::AutoMelee);
        CHECK(animator.throwing());
        for (s32 frame = 0; frame < 60 && animator.throwing(); ++frame) {
            animator.update(PlayerMotion::Stand, kTicks, kStep);
        }
        REQUIRE(animator.action() == Action::Ready);
        // The old throw's button edge must not suppress contact attacks forever.
        REQUIRE(animator.canAutoMelee());
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::AutoMelee);
        CHECK(animator.action() == Action::Quick1);
        CHECK(animator.meleeChain() == 0);
    }
}

TEST_CASE("item animation events separate breath entry from hammer and gauntlet impact",
          "[game][items][animation]") {
    const TreeInfo tree = meleeTree();
    for (const auto deed :
         {PlayerDeed::Hammer, PlayerDeed::Breathe, PlayerDeed::FireLeft, PlayerDeed::FireRight}) {
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.update(PlayerMotion::Stand, kTicks, kStep, deed);
        REQUIRE(animator.itemAttacking());
        CHECK_FALSE(animator.turboBegan());
        CHECK(paceOfCurrent(animator) == 0);
        s32 emitted = animator.itemReleased() == deed ? 1 : 0;
        CHECK(emitted == (deed == PlayerDeed::Breathe ? 1 : 0));
        for (s32 frame = 0; frame < 30; ++frame) {
            animator.update(PlayerMotion::Stand, kTicks, kStep);
            emitted += animator.itemReleased() == deed ? 1 : 0;
            CHECK_FALSE(animator.released());
            CHECK_FALSE(animator.strongReleased());
            CHECK_FALSE(animator.superReleased());
        }
        CHECK(emitted == 1);
        CHECK(animator.action() == Action::Ready);
        animator.update(PlayerMotion::Stand, kTicks, kStep, deed);
        animator.update(PlayerMotion::Stand, 30, 0.5f, PlayerDeed::Die);
        CHECK(animator.itemReleased() == PlayerDeed::None);
    }
}

TEST_CASE("held close attacks chain quick swings without ever throwing a weapon",
          "[game][players][animation][melee]") {
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Melee);
    REQUIRE(animator.action() == Action::Quick1);
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::Melee) ==
            PlayerAnimator::kQuickMeleePace);
    s32 hits = 0;
    for (s32 frame = 0; frame < 30; ++frame) {
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Melee);
        CHECK_FALSE(animator.released());
        CHECK_FALSE(animator.strongReleased());
        if (animator.meleeStruck()) {
            ++hits;
            CHECK(animator.action() == (hits % 2 != 0 ? Action::Quick2 : Action::Quick3));
            CHECK(animator.meleeBlow() == MeleeBlow::Plain);
        }
    }
    REQUIRE(hits >= 3);
    for (s32 frame = 0; frame < 25; ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep);
        CHECK_FALSE(animator.released());
    }
    CHECK(animator.action() == Action::Ready);
    CHECK_FALSE(animator.meleeStruck());
}

TEST_CASE("slow and low melee contacts occur once per completed swing and cancel on damage",
          "[game][players][animation][melee]") {
    const TreeInfo tree = meleeTree();
    for (const PlayerDeed deed :
         {PlayerDeed::MeleeSlow, PlayerDeed::MeleeLow, PlayerDeed::MeleeSlowLow}) {
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.update(PlayerMotion::Stand, kTicks, kStep, deed);
        REQUIRE(animator.meleeing());
        s32 contacts = 0;
        for (s32 frame = 0; frame < 30; ++frame) {
            animator.update(PlayerMotion::Stand, kTicks, kStep);
            if (animator.meleeStruck()) {
                ++contacts;
                MeleeBlow expected = MeleeBlow::Plain;
                if (deed == PlayerDeed::MeleeSlow) {
                    expected = MeleeBlow::Heavy;
                } else if (deed == PlayerDeed::MeleeLow) {
                    expected = MeleeBlow::Kick;
                }
                CHECK(animator.meleeBlow() == expected);
            }
            CHECK_FALSE(animator.released());
            CHECK_FALSE(animator.strongReleased());
        }
        CHECK(contacts == 1);
        CHECK(animator.action() == Action::Ready);
    }
    for (const PlayerDeed interrupt : {PlayerDeed::Flinch, PlayerDeed::Die, PlayerDeed::Reel}) {
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
        animator.update(PlayerMotion::Stand, 30, 0.5f, interrupt);
        CHECK_FALSE(animator.meleeStruck());
        CHECK_FALSE(animator.meleeing());
    }
}

/** Steps with `deed` until the body leaves `action`, at most `limit` updates. */
Action playOut(PlayerAnimator& animator, Action action, PlayerDeed deed, s32 limit = 30) {
    for (s32 frame = 0; frame < limit && animator.action() == action; ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, deed);
    }
    return animator.action();
}

TEST_CASE("automatic melee follows a slow recovery at its natural boundary without a stance gap",
          "[player-animation][melee][auto-melee]") {
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::MeleeSlow);
    REQUIRE(animator.action() == Action::SlowStart);
    REQUIRE(playOut(animator, Action::SlowStart, PlayerDeed::None) == Action::SlowSwing);
    REQUIRE(playOut(animator, Action::SlowSwing, PlayerDeed::None) == Action::SlowRecover);
    REQUIRE(animator.canAutoMelee());
    // The request is eligible, but cannot truncate the authored recovery.
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::AutoMelee);
    CHECK(animator.action() == Action::SlowRecover);
    for (s32 frame = 0; frame < 30 && animator.action() == Action::SlowRecover; ++frame) {
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::AutoMelee);
    }
    CHECK(animator.action() == Action::Quick1);
    CHECK(animator.meleeChain() == 0);
}

TEST_CASE("an attack edge survives throw recovery until the following close swing",
          "[player-animation][melee][auto-melee]") {
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
    REQUIRE(playOut(animator, Action::Throw, PlayerDeed::Attack) == Action::ThrowRelease);
    // A strong press is buffered while the ranged release still owns the action.
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::MeleeSlow);
    REQUIRE(playOut(animator, Action::ThrowRelease, PlayerDeed::MeleeSlow) == Action::ThrowRecover);
    CHECK_FALSE(animator.canAutoMelee());
    // Keep it held throughout: no new edge can hide a lost buffer at recovery entry.
    REQUIRE(playOut(animator, Action::ThrowRecover, PlayerDeed::MeleeSlow) == Action::SlowStart);
    CHECK(animator.meleeChain() == 1);
}

TEST_CASE("a strong press within a chain of swings makes the chain's power swing",
          "[game][players][animation][melee]") {
    const TreeInfo tree = meleeTree();
    // First swing, then a strong press: the close power swing, three times the harm.
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
    REQUIRE(animator.action() == Action::Quick1);
    CHECK(animator.meleeChain() == 1);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::MeleeSlow);
    REQUIRE(playOut(animator, Action::Quick1, PlayerDeed::None) == Action::PowerClose);
    CHECK(animator.turboBegan());
    CHECK(animator.meleeBlow() == MeleeBlow::Plain); // the swing that gave way to it
    CHECK(paceOfCurrent(animator) == Approx(0.5f));
    s32 power = 0;
    for (s32 frame = 0; frame < 30; ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep);
        power += animator.meleeBlow() == MeleeBlow::Power ? 1 : 0;
    }
    CHECK(power == 1);
    CHECK(animator.action() == Action::Ready);
    CHECK(animator.meleeChain() == 0);

    // Tapped: each fresh press counts, so the second strong press makes the medium one and
    // the third the spin.
    for (const auto& [taps, expected] :
         {std::pair{2, Action::PowerMed}, std::pair{3, Action::Spin}}) {
        PlayerAnimator tapped;
        REQUIRE(tapped.bind(tree, Entrance::Skip));
        tapped.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
        for (s32 tap = 1; tap < taps; ++tap) {
            const Action swing = tapped.action();
            tapped.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::None);
            tapped.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
            REQUIRE(playOut(tapped, swing, PlayerDeed::Melee) != swing);
        }
        CHECK(tapped.meleeChain() == taps);
        tapped.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::None);
        tapped.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::MeleeSlow);
        CHECK(playOut(tapped, tapped.action(), PlayerDeed::None) == expected);
    }

    // Held without pressing again, the chain starts over and a strong press is not buffered:
    // it only carries the swings on.
    PlayerAnimator held;
    REQUIRE(held.bind(tree, Entrance::Skip));
    held.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
    REQUIRE(playOut(held, Action::Quick1, PlayerDeed::Melee) == Action::Quick2);
    CHECK(held.meleeChain() == 0);
    held.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::MeleeSlow);
    CHECK(playOut(held, Action::Quick2, PlayerDeed::None) == Action::Quick3);
    CHECK(held.meleeChain() == 1);

    // A buffered strong press after a kick makes the low power swing.
    PlayerAnimator kick;
    REQUIRE(kick.bind(tree, Entrance::Skip));
    kick.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::MeleeLow);
    REQUIRE(kick.action() == Action::LowKick);
    kick.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::MeleeSlow);
    CHECK(playOut(kick, Action::LowKick, PlayerDeed::None) == Action::PowerLow);
}

TEST_CASE("automatic melee can count held close swings without changing manual press chains",
          "[game][players][animation][melee][held-melee-chain]") {
    const TreeInfo tree = meleeTree();
    for (const bool enabled : {false, true}) {
        for (const bool tapped : {false, true}) {
            for (const s32 swings : {1, 2, 3}) {
                CAPTURE(enabled, tapped, swings);
                PlayerAnimator animator;
                REQUIRE(animator.bind(tree, Entrance::Skip));
                const auto step = [&](PlayerDeed deed) {
                    animator.update(PlayerMotion::Stand, kTicks, kStep, deed, enabled);
                };
                step(PlayerDeed::Melee);
                REQUIRE(animator.action() == Action::Quick1);
                for (s32 swing = 1; swing < swings; ++swing) {
                    const auto previous = animator.action();
                    if (tapped) {
                        step(PlayerDeed::None);
                    }
                    for (s32 tick = 0; tick < 90 && animator.action() == previous; ++tick) {
                        step(PlayerDeed::Melee);
                    }
                    REQUIRE(animator.action() != previous);
                }
                const bool fullChain = enabled || tapped;
                CHECK(animator.meleeChain() == (fullChain ? swings : (swings == 1 ? 1 : 0)));
                const auto previous = animator.action();
                step(PlayerDeed::MeleeSlow);
                for (s32 tick = 0; tick < 90 && animator.action() == previous; ++tick) {
                    step(PlayerDeed::None);
                }
                if (fullChain || swings == 1) {
                    const Action expected = swings == 1   ? Action::PowerClose
                                            : swings == 2 ? Action::PowerMed
                                                          : Action::Spin;
                    CHECK(animator.action() == expected);
                } else if (swings == 2) {
                    CHECK(animator.action() == Action::Quick3);
                } else {
                    CHECK(animator.action() == Action::Quick2);
                }
            }
        }
    }
}

TEST_CASE("a strong press during kick recovery retains the low finisher window",
          "[game][players][animation][melee][alpha-melee-flow]") {
    const TreeInfo tree = meleeTree();
    for (const s32 rate : {30, 60, 120}) {
        for (const bool finish : {false, true}) {
            CAPTURE(rate, finish);
            const f32 seconds = 1.0f / static_cast<f32>(rate);
            PlayerAnimator animator;
            REQUIRE(animator.bind(tree, Entrance::Skip));
            animator.setMelee({MeleeRange::Swing, true, 0});
            animator.update(PlayerMotion::Stand, 1, seconds, PlayerDeed::MeleeLow);
            REQUIRE(animator.action() == Action::LowKick);
            for (s32 frame = 0; frame < rate && animator.action() == Action::LowKick; ++frame) {
                animator.update(PlayerMotion::Stand, 1, seconds);
            }
            REQUIRE(animator.action() == Action::LowKickRecover);
            REQUIRE(animator.meleeChain() == 1);
            // DoPlayerAction's P_ATTACK_KICK_R repeats the same buffered-strong
            // branch as the kick itself; releasing the button does not lose it.
            animator.update(PlayerMotion::Stand, 1, seconds,
                            finish ? PlayerDeed::MeleeSlowLow : PlayerDeed::None);
            for (s32 frame = 0; frame < rate && animator.action() == Action::LowKickRecover;
                 ++frame) {
                animator.update(PlayerMotion::Stand, 1, seconds);
                CHECK_FALSE(animator.released());
                CHECK_FALSE(animator.strongReleased());
            }
            CHECK(animator.action() == (finish ? Action::PowerLow : Action::Ready));
            CHECK(animator.turboBegan() == finish);
        }
    }
}

TEST_CASE("swings turn to where their target lies", "[game][players][animation][melee]") {
    const TreeInfo tree = meleeTree();
    struct Case {
        f32 yaw;
        Action first;  ///< from the first swing
        Action second; ///< in place of the second
    };
    for (const Case& c :
         {Case{2.5f, Action::Turn, Action::Turn2}, Case{-2.5f, Action::TurnLeft, Action::TurnLeft2},
          Case{1.2f, Action::Right, Action::Right2}, Case{-1.2f, Action::Left, Action::Left2},
          Case{0.5f, Action::Quick1, Action::Quick2}}) {
        CAPTURE(c.yaw);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.setMelee(MeleeSense{MeleeRange::Swing, false, c.yaw});
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
        CHECK(animator.action() == c.first);
        CHECK(animator.turnScale() == Approx(c.first == Action::Quick1 ? 0.0f : 1.0f));
        s32 plain = 0;
        for (s32 frame = 0; frame < 30; ++frame) {
            animator.update(PlayerMotion::Stand, kTicks, kStep);
            plain += animator.meleeBlow() == MeleeBlow::Plain ? 1 : 0;
        }
        CHECK(plain == 1);
        CHECK(animator.action() == Action::Ready);
        // The second swing of a chain turns with its own sequences.
        animator.setMelee(MeleeSense{});
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
        animator.setMelee(MeleeSense{MeleeRange::Swing, false, c.yaw});
        const Action first = animator.action();
        CHECK(playOut(animator, first, PlayerDeed::Melee) == c.second);
    }
}

TEST_CASE("moveScale answers for the action current when the last update began",
          "[game][players][animation][melee]") {
    // DoPlayerAction keys the pace on the action it is entered with (r30, 0x800AC0A0) and
    // PlayerMotion reads it before the next DoPlayerAction (0x80081C08): a new action's pace
    // governs the step two updates on. Its turn, read after DoPlayerAction (0x80085464),
    // governs the next one.
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Run, kTicks, kStep);
    REQUIRE(animator.action() == Action::Run1);
    CHECK(animator.moveScale() == 1.0f); // the stance's, current as the run began
    animator.update(PlayerMotion::Run, kTicks, kStep);
    CHECK(animator.moveScale() == PlayerAnimator::kRunPace);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Melee);
    REQUIRE(animator.action() == Action::Quick1);
    CHECK(animator.moveScale() == PlayerAnimator::kRunPace);
    CHECK(animator.turnScale() == 0.0f);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Melee);
    REQUIRE(animator.action() == Action::Quick1);
    CHECK(animator.moveScale() == PlayerAnimator::kQuickMeleePace);
    // Its end leaves the swing's pace for one more update, while what follows turns at once.
    s32 frames = 0;
    while (animator.meleeing() && frames++ < 60) {
        animator.update(PlayerMotion::Run, kTicks, kStep);
    }
    REQUIRE(animator.action() == Action::Ready);
    CHECK(animator.moveScale() == PlayerAnimator::kQuickMeleePace);
    CHECK(animator.turnScale() == 1.0f);
    animator.update(PlayerMotion::Run, kTicks, kStep);
    CHECK(animator.moveScale() == 1.0f);
    // Restored, it answers for the action current as the saved update began, not for the
    // swing that update started.
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Melee);
    REQUIRE(animator.action() == Action::Quick1);
    PlayerAnimator restored;
    REQUIRE(restored.bind(tree, Entrance::Skip));
    REQUIRE(restored.restore(animator.checkpoint()));
    CHECK(restored.moveScale() == animator.moveScale());
    CHECK(restored.moveScale() != PlayerAnimator::kQuickMeleePace);
}

TEST_CASE("a step carries a swing to what is a pace away", "[game][players][animation][melee]") {
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.setMelee(MeleeSense{MeleeRange::Step, false, 0.0f});
    // Standing still, a thing a pace away is not stepped to.
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
    CHECK(animator.action() == Action::Quick1);
    PlayerAnimator stepping;
    REQUIRE(stepping.bind(tree, Entrance::Skip));
    stepping.setMelee(MeleeSense{MeleeRange::Step, false, 0.0f});
    stepping.update(PlayerMotion::Walk, kTicks, kStep, PlayerDeed::Melee);
    REQUIRE(stepping.action() == Action::Step1);
    CHECK(stepping.lunging());
    CHECK(paceOfCurrent(stepping, PlayerMotion::Walk, PlayerDeed::Melee) == Approx(1.0f));
    CHECK(stepping.turnScale() == Approx(0.25f));
    stepping.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
    CHECK(stepping.moveScale() == Approx(0.5f)); // on at half pace with the stick let go
    // Still a pace away, the chain steps again; within a swing it swings.
    CHECK(playOut(stepping, Action::Step1, PlayerDeed::Melee) == Action::Step2);
    CHECK(stepping.meleeBlow() == MeleeBlow::Heavy);
    stepping.setMelee(MeleeSense{});
    CHECK(playOut(stepping, Action::Step2, PlayerDeed::Melee) == Action::Quick3);

    // Cut in from the second half of a walk, the step is the walking strike.
    PlayerAnimator walker;
    REQUIRE(walker.bind(tree, Entrance::Skip));
    walker.update(PlayerMotion::Walk, kTicks, kStep);
    for (s32 frame = 0; frame < 30 && walker.action() != Action::Walk2; ++frame) {
        walker.update(PlayerMotion::Walk, kTicks, kStep);
    }
    REQUIRE(walker.action() == Action::Walk2);
    walker.setMelee(MeleeSense{MeleeRange::Step, false, 0.0f});
    walker.update(PlayerMotion::Walk, kTicks, kStep, PlayerDeed::Melee);
    CHECK(walker.action() == Action::WalkStrike);
}

TEST_CASE("power swings pace the classes as they did, and the low one borrows the close one's",
          "[game][players][animation][melee]") {
    TreeInfo tree = meleeTree();
    const auto lowFirst = std::ranges::find(tree.sequences, "ATTPWRALOW", &TreeSequenceInfo::name);
    REQUIRE(lowFirst != tree.sequences.end());
    tree.sequences.erase(lowFirst, lowFirst + 2); // ATTPWRALOW and ATTPWRALOWR, as the knight
    struct Case {
        s32 character;
        f32 pace;
        f32 turn;
    };
    // Warrior, wizard, knight, sorceress.
    for (const Case& c :
         {Case{0, 0.5f, 1.0f}, Case{2, 0.25f, 1.0f}, Case{5, 0.0f, 0.0f}, Case{6, 0.0f, 0.0f}}) {
        CAPTURE(c.character);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.setCharacter(c.character);
        animator.setMelee(MeleeSense{MeleeRange::Swing, true, 0.0f});
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::MeleeSlow);
        REQUIRE(playOut(animator, Action::Quick1, PlayerDeed::None) == Action::PowerLow);
        CHECK(animator.sequenceOf(Action::PowerLow) == animator.sequenceOf(Action::PowerClose));
        CHECK(paceOfCurrent(animator) == Approx(0.25f));
        CHECK(animator.turnScale() == Approx(1.0f));
        PlayerAnimator close;
        REQUIRE(close.bind(tree, Entrance::Skip));
        close.setCharacter(c.character);
        close.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
        close.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::MeleeSlow);
        REQUIRE(playOut(close, Action::Quick1, PlayerDeed::None) == Action::PowerClose);
        CHECK(paceOfCurrent(close) == Approx(c.pace));
        CHECK(close.turnScale() == Approx(c.turn));
    }
}

TEST_CASE("a turbo move cuts a close attack off", "[game][players][animation][melee]") {
    const TreeInfo tree = meleeTree();
    TreeInfo withTurbo = tree;
    TreeSequenceInfo turbo;
    turbo.name = "ATTPWRB";
    turbo.frames = 20;
    turbo.frameRate = 30;
    turbo.trackOfNode = {-1};
    withTurbo.sequences.push_back(turbo);
    turbo.name = "ATTPWRATHROW";
    withTurbo.sequences.push_back(turbo);
    PlayerAnimator animator;
    REQUIRE(animator.bind(withTurbo, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Melee);
    REQUIRE(animator.meleeing());
    CHECK(animator.canBegin(PlayerDeed::TurboStrong));
    CHECK_FALSE(animator.canBegin(PlayerDeed::StrongAttack));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::TurboStrong);
    CHECK(animator.action() == Action::TurboStrong);
    CHECK_FALSE(animator.meleeStruck());
}

TEST_CASE("a pickup's gesture plays through at full pace; a gag loops while it lasts",
          "[game][players][animation][pickup]") {
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Pick);
    REQUIRE(animator.action() == Action::Pick);
    CHECK(paceOfCurrent(animator) == Approx(1.0f));
    CHECK_FALSE(animator.reacting());
    // An attack waits for the gesture's end (P_PICKUP).
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Attack);
    CHECK(animator.action() == Action::Pick);
    CHECK(playOut(animator, Action::Pick, PlayerDeed::Attack) == Action::Throw);

    // Retching loops while asked for and, let go of, ends its cycle.
    PlayerAnimator gag;
    REQUIRE(gag.bind(tree, Entrance::Skip));
    gag.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Gag);
    REQUIRE(gag.action() == Action::Gag);
    for (s32 frame = 0; frame < 20; ++frame) {
        gag.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Gag);
        CHECK(gag.action() == Action::Gag);
    }
    CHECK(playOut(gag, Action::Gag, PlayerDeed::None) == Action::Ready);
    // A walk cuts in only past its first frames.
    PlayerAnimator walker;
    REQUIRE(walker.bind(tree, Entrance::Skip));
    walker.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Gag);
    walker.update(PlayerMotion::Walk, kTicks, kStep);
    CHECK(walker.action() == Action::Gag);
}

TEST_CASE("a shield on the arm has its own stance and a gait at a run's pace",
          "[game][players][animation][shield]") {
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.setShielded(true);
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    CHECK(animator.action() == Action::ShieldReady);
    for (s32 frame = 0; frame < 20; ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep);
        CHECK(animator.action() == Action::ShieldReady); // looping, never fidgeting
    }
    animator.update(PlayerMotion::Walk, kTicks, kStep);
    CHECK(animator.action() == Action::ShieldRun);
    CHECK(paceOfCurrent(animator, PlayerMotion::Walk) == Approx(PlayerAnimator::kRunPace));
    for (s32 frame = 0; frame < 20; ++frame) {
        animator.update(PlayerMotion::Walk, kTicks, kStep);
        CHECK(animator.action() == Action::ShieldRun);
    }
    animator.setShielded(false);
    CHECK(playOut(animator, Action::ShieldRun, PlayerDeed::None) == Action::Ready);
}

TEST_CASE("the shield's gait comes down on its first foot each time its cycle comes round, and "
          "the charge as it ends",
          "[game][players][animation][shield][footfall]") {
    TreeInfo tree = meleeTree();
    TreeSequenceInfo charge = tree.sequences.front();
    charge.name = "SHOVE";
    charge.frames = 8;
    charge.repeats = false;
    tree.sequences.push_back(charge);
    for (const s32 rate : {30, 60}) {
        CAPTURE(rate);
        const s32 ticks = 60 / rate;
        const f32 seconds = 1.0f / static_cast<f32>(rate);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        animator.setShielded(true);
        animator.update(PlayerMotion::Run, ticks, seconds);
        REQUIRE(animator.action() == Action::ShieldRun);
        // Six frames a cycle at thirty a second: fourteen cycles come round in just under three
        // seconds, each on the first foot and nothing in between.
        u64 cycle = animator.player().generation();
        s32 rounds = 0;
        for (s32 step = 1; step < 3 * rate; ++step) {
            animator.update(PlayerMotion::Run, ticks, seconds);
            REQUIRE(animator.action() == Action::ShieldRun);
            const bool round = animator.player().generation() != cycle;
            cycle = animator.player().generation();
            rounds += round ? 1 : 0;
            CHECK(animator.footfall() ==
                  (round ? PlayerAnimator::Foot::First : PlayerAnimator::Foot::None));
        }
        CHECK(rounds == 14);
        // The charge cuts the gait short, which comes down as it gives way, and plays through
        // to come down on its first foot as it ends.
        animator.update(PlayerMotion::Stand, ticks, seconds, PlayerDeed::Shove);
        REQUIRE(animator.action() == Action::Shove);
        CHECK(animator.footfall() == PlayerAnimator::Foot::First);
        for (s32 step = 0; step < 2 * rate && animator.action() == Action::Shove; ++step) {
            animator.update(PlayerMotion::Stand, ticks, seconds);
            if (animator.action() == Action::Shove) {
                CHECK(animator.footfall() == PlayerAnimator::Foot::None);
            }
        }
        CHECK(animator.action() == Action::ShieldReady);
        CHECK(animator.footfall() == PlayerAnimator::Foot::First);
    }
}

TEST_CASE("a halo reaches out to Death, holds him in a loop and lets go",
          "[game][players][animation][death]") {
    const TreeInfo tree = meleeTree();
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.update(PlayerMotion::Walk, kTicks, kStep, PlayerDeed::DeathGrab);
    REQUIRE(animator.action() == Action::DeathGrabStart); // at once, from anything
    CHECK(animator.grabbingDeath());
    // It walks on as it holds him (DoPlayerAction's last case: rows 29-31 pace as the stance).
    CHECK(paceOfCurrent(animator, PlayerMotion::Walk, PlayerDeed::DeathGrab) == 1.0f);
    CHECK(playOut(animator, Action::DeathGrabStart, PlayerDeed::DeathGrab) == Action::DeathGrab);
    for (s32 frame = 0; frame < 20; ++frame) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::DeathGrab);
        CHECK(animator.action() == Action::DeathGrab);
    }
    animator.update(PlayerMotion::Stand, kTicks, kStep);
    CHECK(animator.action() == Action::DeathGrabRelease);
    CHECK(playOut(animator, Action::DeathGrabRelease, PlayerDeed::None) == Action::Ready);
}

TEST_CASE("a body pushed along shows it instead of standing or walking",
          "[game][players][animation]") {
    TreeInfo tree = classTree();
    TreeSequenceInfo sequence = tree.sequences.front();
    sequence.name = "PUSHED";
    sequence.frames = 8;
    tree.sequences.push_back(sequence);
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    animator.setPushed(true);
    REQUIRE(stepsUntil(animator, PlayerMotion::Walk, Action::Pushed, 60) < 60);
    for (s32 i = 0; i < 30; ++i) { // looped while it lasts
        animator.update(PlayerMotion::Stand, kTicks, kStep);
        REQUIRE(animator.action() == Action::Pushed);
    }
    REQUIRE(animator.moveScale() == 1.0f);
    // A throw is not pushed aside.
    animator.update(PlayerMotion::Stand, kTicks, kStep, true);
    REQUIRE(animator.throwing());
    animator.setPushed(false);
    REQUIRE(stepsUntil(animator, PlayerMotion::Stand, Action::Ready, 120) < 120);
}

/** The class tree with the combo sequences of the given lengths. */
TreeInfo comboTree(bool secondAct) {
    TreeInfo tree = classTree();
    const auto add = [&tree](const char* name, s32 frames, bool repeats = false) {
        TreeSequenceInfo sequence = tree.sequences.front();
        sequence.name = name;
        sequence.frames = frames;
        sequence.repeats = repeats;
        tree.sequences.push_back(sequence);
    };
    add("COMBOACT1", 12);
    if (secondAct) {
        add("COMBOACT2", 6, true);
        add("COMBOACT3", 8);
    }
    add("COMBOWAR1", 12);
    add("COMBOWAR2", 4, true);
    add("COMBOWAR3", 6);
    add("COMBOVAL", 12);
    add("COMBODWF1", 12);
    add("COMBODWF2", 4, true);
    add("COMBODWF3", 6);
    return tree;
}

TEST_CASE("the combo move cuts in, plays its acts through unheeding, and the dwarf's second act "
          "loops while the ride lasts",
          "[game][players][animation][combo]") {
    const TreeInfo warrior = comboTree(false);
    PlayerAnimator animator;
    REQUIRE(animator.bind(warrior, Entrance::Skip));
    REQUIRE(animator.canBegin(PlayerDeed::Combo));
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 10) < 10);
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Combo);
    REQUIRE(animator.action() == Action::ComboAct1);
    REQUIRE(animator.turboBegan());
    REQUIRE(animator.comboing());
    REQUIRE(animator.turboing());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::Attack) == 0.0f);
    REQUIRE(animator.turnScale() == 0.0f);
    REQUIRE_FALSE(animator.canBegin(PlayerDeed::TurboFull));
    REQUIRE_FALSE(animator.comboTakeable());
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::Attack);
    REQUIRE(animator.action() == Action::ComboAct1);
    // With no second act it ends into whatever is asked.
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 30) < 30);
    REQUIRE(animator.comboTakeable());
    // The dwarf's: the first act gives way to the second, which loops while the ride is
    // asked for and then cuts to the third at once.
    const TreeInfo dwarf = comboTree(true);
    PlayerAnimator rider;
    REQUIRE(rider.bind(dwarf, Entrance::Skip));
    rider.setCombo(-1, true);
    rider.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::Combo);
    REQUIRE(rider.action() == Action::ComboAct1);
    REQUIRE(stepsUntil(rider, PlayerMotion::Stand, Action::ComboAct2, 30) < 30);
    for (s32 i = 0; i < 20; ++i) {
        rider.update(PlayerMotion::Stand, kTicks, kStep);
        REQUIRE(rider.action() == Action::ComboAct2);
    }
    rider.setCombo(-1, false);
    rider.update(PlayerMotion::Stand, kTicks, kStep);
    REQUIRE(rider.action() == Action::ComboAct3);
    REQUIRE(rider.comboing());
    REQUIRE(stepsUntil(rider, PlayerMotion::Stand, Action::Ready, 30) < 30);
    // A class without COMBOACT1 has no combo.
    const TreeInfo plain = classTree();
    PlayerAnimator none;
    REQUIRE(none.bind(plain, Entrance::Skip));
    REQUIRE_FALSE(none.canBegin(PlayerDeed::Combo));
}

TEST_CASE("a partner held plays the grabber's class sequence once, thrown loops its flight and "
          "lands when let go",
          "[game][players][animation][combo]") {
    const TreeInfo tree = comboTree(false);
    PlayerAnimator animator;
    REQUIRE(animator.bind(tree, Entrance::Skip));
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 10) < 10);
    animator.setCombo(0, false); // in a warrior's hands
    animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::ComboHeld);
    REQUIRE(animator.action() == Action::ComboWar1);
    REQUIRE(animator.comboBound());
    REQUIRE(paceOfCurrent(animator, PlayerMotion::Run, PlayerDeed::ComboHeld) == 0.0f);
    REQUIRE_FALSE(animator.comboTakeable());
    REQUIRE_FALSE(animator.canBegin(PlayerDeed::Combo));
    // Held on to its end, the sequence holds its last frame.
    for (s32 i = 0; i < 30; ++i) {
        animator.update(PlayerMotion::Run, kTicks, kStep, PlayerDeed::ComboHeld);
        REQUIRE(animator.action() == Action::ComboWar1);
    }
    // Let fly, it loops the pinball; let go of, it lands at once and then stands.
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboThrown);
    REQUIRE(animator.action() == Action::ComboWar2);
    REQUIRE(animator.comboThrown());
    for (s32 i = 0; i < 20; ++i) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboThrown);
        REQUIRE(animator.action() == Action::ComboWar2);
    }
    animator.update(PlayerMotion::Run, kTicks, kStep);
    REQUIRE(animator.action() == Action::ComboWar3);
    REQUIRE(stepsUntil(animator, PlayerMotion::Run, Action::Run1, 30) < 30);
    // Which sequence is by the grabber's class; a class with no thrown sequence is only held.
    animator.setCombo(1, false);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboHeld);
    REQUIRE(animator.action() == Action::ComboVal);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboThrown);
    REQUIRE(animator.action() == Action::ComboVal);
    REQUIRE(PlayerAnimator::comboHeldActionOf(4) == Action::ComboDwf1);
    REQUIRE(PlayerAnimator::comboThrownActionOf(4) == Action::ComboDwf2);
    REQUIRE(PlayerAnimator::comboThrownActionOf(7) == Action::Ready);
    REQUIRE(PlayerAnimator::comboHeldActionOf(9) == Action::Ready);
    REQUIRE(animator.turnScale() == 0.0f);
    // The held sequence plays out before the flight takes over (action.c 1008's mode 0).
    animator.setCombo(4, false);
    s32 frames = 0;
    while (animator.action() == Action::ComboVal && frames < 30) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboThrown);
        ++frames;
    }
    REQUIRE(animator.action() == Action::ComboDwf2);
    REQUIRE(frames > 0);
    REQUIRE(frames <= 12);
    REQUIRE(animator.turnScale() == Approx(0.5f));
}

TEST_CASE("the real class trees carry the combo sequences the original's table names",
          "[game][players][animation][combo][assets]") {
    struct Expected {
        const char* code;
        Action held;
        bool thrown;
    };
    const std::array<Expected, 8> classes{{{"WAR", Action::ComboWar1, true},
                                           {"VAL", Action::ComboVal, false},
                                           {"WIZ", Action::ComboWiz, false},
                                           {"ARC", Action::ComboArc, false},
                                           {"DWF", Action::ComboDwf1, true},
                                           {"KNI", Action::ComboKni, false},
                                           {"SOR", Action::ComboSor, false},
                                           {"JES", Action::ComboJes, false}}};
    for (usize c = 0; c < classes.size(); ++c) {
        const auto path =
            test::assetOrSkip(std::string("PLAYERS/") + classes[c].code + "/ANIM/ANIM.PS2");
        AnimationSet actions;
        REQUIRE(actions.load(path.parent_path()));
        const auto found = actions.find(classes[c].code);
        REQUIRE(found.has_value());
        const TreeInfo& tree = actions.tree(*found);
        PlayerAnimator animator;
        REQUIRE(animator.bind(tree, Entrance::Skip));
        REQUIRE(animator.canBegin(PlayerDeed::Combo));
        REQUIRE(animator.sequenceOf(Action::ComboAct1) != animator.sequenceOf(Action::Ready));
        // Only the dwarf has the second and third acts.
        const bool dwarf = std::string(classes[c].code) == "DWF";
        REQUIRE((animator.sequenceOf(Action::ComboAct2) != animator.sequenceOf(Action::Ready)) ==
                dwarf);
        animator.setCombo(static_cast<s32>(c), false);
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboHeld);
        REQUIRE(animator.action() == classes[c].held);
        // Let fly, the held sequence plays out and then the flight loops, for the warrior's
        // and the dwarf's partners alone.
        for (s32 frame = 0; frame < 100 && !animator.comboThrown(); ++frame) {
            animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboThrown);
        }
        REQUIRE(animator.comboThrown() == classes[c].thrown);
    }
    // The warrior's partner is let fly once COMBOWAR1 has played (its thirty frames).
    const auto path = test::assetOrSkip("PLAYERS/WAR/ANIM/ANIM.PS2");
    AnimationSet actions;
    REQUIRE(actions.load(path.parent_path()));
    const auto warrior = actions.find("WAR");
    REQUIRE(warrior.has_value());
    PlayerAnimator animator;
    REQUIRE(animator.bind(actions.tree(*warrior), Entrance::Skip));
    animator.setCombo(0, false);
    animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboHeld);
    REQUIRE(animator.action() == Action::ComboWar1);
    s32 frames = 0;
    while (animator.action() == Action::ComboWar1 && frames < 60) {
        animator.update(PlayerMotion::Stand, kTicks, kStep, PlayerDeed::ComboThrown);
        ++frames;
    }
    REQUIRE(animator.action() == Action::ComboWar2);
    REQUIRE(frames == 30);
}

} // namespace
