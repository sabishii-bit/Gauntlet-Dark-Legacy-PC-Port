#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"

#include "LegendsSkorneGameplayFixture.h"
#include "expansions/n64/audio/LegendsSoundTable.h"

TEST_CASE("Hell2 enters through its native initial pose and completes START before turning",
          "[legends][native-hell2][native-skorn-gameplay][assets]") {
    SkorneScene test(1, false, "hell2");
    test.scene.setCheats(0, {.god = true});
    const auto& bosses = test.scene.bosses();
    REQUIRE(bosses.present());
    REQUIRE_FALSE(bosses.view().awake);
    REQUIRE(bosses.moveName() == "INIT");
    const auto& stock = test.stock();
    const auto initial = stock.tree->findSequence("INIT");
    const auto start = stock.tree->findSequence("STRT");
    const auto ready = stock.tree->findSequence("REDY");
    REQUIRE(initial);
    REQUIRE(start);
    REQUIRE(ready);
    REQUIRE(stock.tree->sequences[*initial].frames == 1);

    TreePose initialPose;
    TreePose startPose;
    initialPose.evaluate(*stock.tree, *initial, 0);
    startPose.evaluate(*stock.tree, *start, 0);
    REQUIRE(initialPose.size() == startPose.size());
    for (usize node = 0; node < initialPose.size(); ++node) {
        CAPTURE(node);
        for (s32 column = 0; column < 4; ++column) {
            for (s32 row = 0; row < 4; ++row) {
                CHECK(initialPose.matrices()[node][column][row] ==
                      Catch::Approx(startPose.matrices()[node][column][row]).margin(.001f));
            }
        }
    }
    const auto first = test.bossState();
    REQUIRE(first.player.sequence == *initial);
    REQUIRE_FALSE(test.bossGeometry().empty());
    s32 startTick = -1;
    s32 readyTick = -1;
    s32 dormantCameraChecks = 0;
    f32 startLastFrame = -1;
    bool moved = false;
    const auto initialGeometry = test.bossGeometry();
    for (s32 tick = 0; tick < 1200; ++tick) {
        test.step();
        const auto state = test.bossState();
        CAPTURE(tick, bosses.moveName(), state.player.frame, state.position.y, state.yaw);
        if (!bosses.view().awake) {
            CHECK(state.player.sequence == *initial);
            CHECK(state.player.frame == 0);
            CHECK(state.yaw == first.yaw);
            if (test.imported->opponentsReady() && !test.scene.animator(0)->entering()) {
                const auto attention = test.imported->cameraAttention();
                const auto camera = test.imported->camera();
                REQUIRE(attention);
                REQUIRE(camera);
                const Vec3 expected = test.scene.actor(0)->position() + camera->up() * 3.0f;
                CHECK(glm::distance(*attention, expected) < .05f);
                ++dormantCameraChecks;
            }
            continue;
        }
        if (startTick < 0) {
            startTick = tick;
            CHECK(bosses.moveName() == "START");
            CHECK(state.player.frame <= 1);
        }
        if (bosses.moveName() == "START") {
            CHECK(state.player.sequence == *start);
            CHECK(state.yaw == first.yaw);
            CHECK(state.player.frame >= startLastFrame);
            startLastFrame = state.player.frame;
            if (tick % 15 == 0) {
                moved |= test.bossGeometry() != initialGeometry;
            }
        } else if (bosses.fighter().moveType() == MoveDefinition::kReady) {
            readyTick = tick;
            CHECK(state.player.sequence == *ready);
            break;
        } else {
            FAIL("Hell2 selected an attack before completing its entrance");
        }
    }
    CAPTURE(startTick, readyTick, startLastFrame, stock.tree->sequences[*start].frames);
    REQUIRE(startTick >= 0);
    REQUIRE(readyTick > startTick);
    CHECK(dormantCameraChecks > 0);
    CHECK(startLastFrame >= stock.tree->sequences[*start].frames - 2);
    CHECK(moved);
}

TEST_CASE("Hell2 ranged chains leave claw and grab to their close-range admission gates",
          "[legends][native-hell2][native-skorn-gameplay][assets]") {
    SkorneScene test(1, false, "hell2");
    test.scene.setCheats(0, {.god = true});
    const auto& bosses = test.scene.bosses();
    for (s32 tick = 0; tick < 1200 && bosses.fighter().moveType() != MoveDefinition::kReady;
         ++tick) {
        test.step();
    }
    REQUIRE(bosses.fighter().moveType() == MoveDefinition::kReady);
    const auto& stock = test.stock();
    for (const auto* const name : {"CLAWL", "GRAB"}) {
        const auto index = stock.data.moveNamed(name);
        REQUIRE(index);
        const auto& move = stock.data.moves()[*index];
        CHECK(move.target.maxDistance == 25);
        CHECK(move.target.allows(20, move.target.yaw, 0));
        CHECK_FALSE(move.target.allows(40, move.target.yaw, 0));
        CHECK((move.flags & MoveDefinition::kLinkedOnly) == 0);
        for (const auto& pattern : stock.data.patterns()) {
            CHECK(std::ranges::find(pattern.moves, static_cast<s32>(*index)) ==
                  pattern.moves.end());
        }
    }
    const auto state = test.bossState();
    const auto feet =
        test.groundedNear(state.position + Vec3{0, 35, 45}, 18, 100, [&](const Vec3& point) {
            const Vec3 delta = point - state.position;
            return glm::length(Vec2{delta.x, delta.z}) > 35 &&
                   std::abs(std::atan2(delta.x, delta.z) - state.yaw) < .2f;
        });
    REQUIRE(feet);
    REQUIRE(test.scene.relocate(*feet));
    std::set<s32> patterns;
    std::set<std::string> attacks;
    for (s32 tick = 0; tick < 1800; ++tick) {
        test.step();
        const auto current = test.bossState();
        const Vec3 delta = test.scene.actor(0)->position() - current.position;
        const f32 distance = glm::length(Vec2{delta.x, delta.z});
        CAPTURE(tick, bosses.moveName(), current.pattern, distance);
        REQUIRE(distance > 25);
        REQUIRE(bosses.moveName() != "CLAWL");
        REQUIRE(bosses.moveName() != "GRAB");
        if (current.pattern >= 0) {
            patterns.insert(current.pattern);
        }
        if (bosses.fighter().moveType() >= MoveDefinition::kAttackFrom) {
            attacks.emplace(bosses.moveName());
        }
    }
    CHECK(patterns.contains(1));
    CHECK(patterns.contains(2));
    CHECK(attacks.contains("FBALL_L"));
    CHECK(attacks.contains("FBALL_R"));
}
TEST_CASE("Hell2 corrected native attack names produce audible scene cues at their authored frames",
          "[legends][native-hell2][native-skorn-gameplay][audio][assets]") {
    if constexpr (!GDL_LEGENDS_AUDIO) {
        SKIP("Native MusyX audio is disabled");
    }
    const auto* const name = GENERATE("SPIKES", "WING_ATTACK", "ROAR");
    SkorneScene test(1, true, "hell2");
    test.scene.setCheats(0, {.god = true});
    const auto& stock = test.stock();
    const auto index = stock.data.moveNamed(name);
    REQUIRE(index);
    const auto& move = stock.data.moves()[*index];
    const auto* cue = stock.data.sound(move.sound);
    REQUIRE(cue);
    const std::string_view expected = name == std::string_view{"SPIKES"}        ? "S_SKORN9ATTCK9"
                                      : name == std::string_view{"WING_ATTACK"} ? "S_SKORN9ATTCK10"
                                                                                : "S_SKORN2PROAR";
    REQUIRE(cue->soundFormat == expected);
    const auto native = test::dataDirectory().parent_path() / "assets/n64/extracted";
    const auto routing = decodeLegendsSoundTable(readFile(native / "_program/game.bin"));
    const u32 row = name == std::string_view{"SPIKES"}        ? 50U
                    : name == std::string_view{"WING_ATTACK"} ? 51U
                                                              : 55U;
    const u16 macro = name == std::string_view{"SPIKES"}        ? u16{134}
                      : name == std::string_view{"WING_ATTACK"} ? u16{125}
                                                                : u16{132};
    CHECK(legendsSoundToken(routing, expected) == (0x10000U | row));
    REQUIRE(row < routing.size());

    CHECK(routing[row].token == 0xffff);
    CHECK(routing[row].replacement == macro);
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    test.imported->playSounds(output, Vec3{10000});
    test.imported->stopSounds();
    output.stopAll();
    std::array<f32, 1600> samples{};
    mixer.mix(samples);
    mixer.mix(samples);
    output.update();
    test.forceMove(name);
    s32 firstAudible = -1;
    f64 energy = 0;
    for (s32 tick = 0; tick < 80; ++tick) {
        test.step();

        test.imported->playSounds(output, Vec3{10000});
        mixer.mix(samples);
        output.update();
        for (const f32 value : samples) {
            CHECK(std::isfinite(value));
            energy += static_cast<f64>(value) * value;
            if (std::abs(value) > .00001f && firstAudible < 0) {
                firstAudible = tick;
            }
        }
    }
    CAPTURE(name, move.soundFrame, firstAudible, energy);
    REQUIRE(firstAudible >= 0);
    CHECK(firstAudible >= move.soundFrame * 2 - 2);
    CHECK(firstAudible <= move.soundFrame * 2 + 12);
    CHECK(energy > .001);
}
