#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"

#include "LegendsSkorneGameplayFixture.h"
#include "game/scenes/play/PlayCombatFacade.h"

TEST_CASE("Normal Skorne scene entry holds its cap then plays both entrance parts before READY",
          "[legends][native-skorn-gameplay][native-skorn-entry][assets]") {

    SkorneScene test(1, false);
    const auto& bosses = test.scene.bosses();
    REQUIRE(bosses.present());
    REQUIRE_FALSE(bosses.view().awake);
    REQUIRE(bosses.moveName() == "INIT");
    const auto& stock = test.stock();
    REQUIRE(stock.initialMoveBeforeWake);
    const auto initialSequence = stock.tree->findSequence("INIT");
    const auto startSequence = stock.tree->findSequence("STRT");
    const auto secondSequence = stock.tree->findSequence("STR2");
    const auto readySequence = stock.tree->findSequence("REDY");
    REQUIRE(initialSequence);
    REQUIRE(startSequence);
    REQUIRE(secondSequence);
    REQUIRE(readySequence);
    const auto initial = test.bossState();
    CHECK(initial.player.sequence == *initialSequence);
    REQUIRE(stock.tree->sequences[*initialSequence].frames == 1);
    CHECK(initial.player.frame == 0);
    const auto initialGeometry = test.bossGeometry();
    REQUIRE_FALSE(initialGeometry.empty());
    REQUIRE(test.capObjects.size() == 43);
    CHECK(test.submittedCapObjects() == test.capObjects.size());
    for (const usize object : test.capObjects) {
        CHECK(test.imported->adapter().worldObjectVisible(object));
        CHECK(test.imported->adapter().worldObjectTransform(object) == Mat4{1});
    }

    int tick = 0;
    int startTick = -1;
    int secondTick = -1;
    int readyTick = -1;
    int attackTick = -1;
    f32 lastStartFrame = -1;
    f32 lastSecondFrame = -1;
    f32 lastReadyFrame = -1;
    bool startSound = false;
    bool secondSound = false;
    usize secondSoundAdmissions = 0;
    bool changedGeometry = false;
    bool movedCap = false;
    for (; tick < 1800; ++tick) {
        test.step();
        const auto state = test.bossState();
        const auto type = bosses.fighter().moveType();
        if (!bosses.view().awake) {
            CHECK(type == MoveDefinition::kInit);
            CHECK(state.player.sequence == *initialSequence);
            CHECK(state.player.frame == 0);
            for (const usize object : test.capObjects) {
                CHECK(test.imported->adapter().worldObjectVisible(object));
                CHECK(test.imported->adapter().worldObjectTransform(object) == Mat4{1});
            }
            if (tick % 30 == 0) {
                CHECK(test.bossGeometry() == initialGeometry);
            }
            continue;
        }
        if (startTick < 0) {
            startTick = tick;
            CHECK(type == MoveDefinition::kStart);
            CHECK(state.player.frame <= 1);
            CHECK(tick / 60.0f >= 4.0f - 0.02f);
        }
        if (type == MoveDefinition::kStart && state.player.sequence == *startSequence) {
            CHECK(readyTick == -1);
            CHECK(secondTick == -1);
            CHECK(state.player.frame >= lastStartFrame);
            lastStartFrame = state.player.frame;
            startSound |= (state.soundsGiven & 1U) != 0;
            for (const usize object : test.capObjects) {
                CHECK(test.imported->adapter().worldObjectVisible(object));
                movedCap |= test.imported->adapter().worldObjectTransform(object) != Mat4{1};
            }

            CHECK((state.soundsGiven & 2U) == 0);
            if (tick % 15 == 0) {
                changedGeometry |= test.bossGeometry() != initialGeometry;
                for (const f32 alpha : {0.0f, 0.25f, 0.75f, 1.0f}) {
                    test.bossGeometry(alpha);
                }
                CHECK(test.bossState().player == state.player);
            }
        } else if (type == MoveDefinition::kStart && state.player.sequence == *secondSequence) {
            if (secondTick < 0) {
                secondTick = tick;
            }
            CHECK(readyTick == -1);
            CHECK(state.player.frame >= lastSecondFrame);
            lastSecondFrame = state.player.frame;
            const bool sounding = (state.soundsGiven & 1U) != 0;
            if (sounding && !secondSound) {
                ++secondSoundAdmissions;
                CHECK(state.player.frame >= 26);
                CHECK(state.player.frame <= 27);
            }
            secondSound = sounding;
            CHECK((state.soundsGiven & 2U) == 0);
        } else if (type == MoveDefinition::kReady) {
            if (readyTick < 0) {
                readyTick = tick;
            }
            CHECK(state.player.sequence == *readySequence);
            lastReadyFrame = state.player.frame;
        } else {
            CHECK(readyTick >= 0);
            CHECK(type >= MoveDefinition::kAttackFrom);
            attackTick = tick;
            break;
        }
    }
    CAPTURE(startTick, secondTick, readyTick, attackTick, lastStartFrame, lastSecondFrame,
            lastReadyFrame);
    REQUIRE(startTick >= 0);
    REQUIRE(secondTick > startTick);
    REQUIRE(readyTick > secondTick);
    REQUIRE(attackTick > readyTick);
    CHECK(lastStartFrame == 50);
    CHECK(startSound);
    CHECK(secondSoundAdmissions == 1);
    CHECK(lastSecondFrame == 82);
    CHECK(changedGeometry);
    CHECK(movedCap);
    CHECK((secondTick - startTick) / 60.0f == Approx(51.0f / 30).margin(0.04f));
    CHECK((readyTick - secondTick) / 60.0f == Approx(83.0f / 30).margin(0.04f));
    CHECK(lastReadyFrame == 59);
    CHECK((attackTick - readyTick) / 60.0f >= 59.0f / 30);
    for (const usize object : test.capObjects) {
        CHECK_FALSE(test.imported->adapter().worldObjectVisible(object));
    }
    CHECK(test.submittedCapObjects() == 0);
}

TEST_CASE("Skorne native projectiles hit a grounded player through the real scene",
          "[legends][native-skorn-gameplay][assets]") {
    const s32 level = GENERATE(1, 99);
    for (const char* move : {"FBALL_L", "FBALL_R"}) {
        DYNAMIC_SECTION(move) {
            SkorneScene test(level);
            const Vec3 feet = test.floor(0, 24);
            REQUIRE(test.scene.relocate(feet));
            test.forceMove(move);
            const auto& definition = test.stock().data.moves()[*test.stock().data.moveNamed(move)];
            const auto* damage = test.stock().data.damage(definition.damage0);
            REQUIRE(damage);
            REQUIRE(damage->type == AttackDefinition::kProjectile);
            const auto* flight = test.stock().data.sound(damage->sound);
            const auto* impact = test.stock().data.sound(damage->hitSound);
            REQUIRE(flight);
            REQUIRE(impact);
            REQUIRE((flight->tree == "ABALL_LOOP" || flight->tree == "EBALL_LOOP"));
            REQUIRE((impact->tree == "ABALL_EXP" || impact->tree == "EBALL_EXP"));
            const auto health = test.scene.liveSave(0)->progress().health;
            f32 minimumHealth = static_cast<f32>(health);
            u32 flightId = 0;
            u32 impactId = 0;
            bool flightVisibleBeforeHit = false;
            bool impactVisible = false;
            for (int tick = 0; tick < 180; ++tick) {
                test.step();
                minimumHealth = std::min(
                    minimumHealth, static_cast<f32>(test.scene.liveSave(0)->progress().health));
                for (usize i = 0; i < test.scene.combat().effects().count(); ++i) {
                    const auto& effect = test.scene.combat().effects().effect(i);
                    if (effect.name == flight->tree && !flightVisibleBeforeHit &&
                        minimumHealth > static_cast<f32>(health - 20)) {
                        flightId = effect.id;
                        flightVisibleBeforeHit = test.visiblySubmits(effect);
                    } else if (effect.name == impact->tree && !impactVisible) {
                        impactId = effect.id;
                        CHECK(effect.scale == Approx(.72f));
                        impactVisible = test.visiblySubmits(effect);
                    }
                }
            }
            CAPTURE(move, level, feet.x, feet.y, feet.z, health, minimumHealth, flightId, impactId);
            CHECK(minimumHealth <= health - 20);
            CHECK(flightId != 0);
            CHECK(impactId != 0);
            CHECK(flightId != impactId);
            CHECK(flightVisibleBeforeHit);
            CHECK(impactVisible);
            const auto current = test.scene.actor(0)->position();
            CHECK(test.world.collision().floorAt(current, 1, 1).has_value());
        }
    }
}

TEST_CASE("Skorne ground punches knock down a real player standing on the arena",
          "[legends][native-skorn-gameplay][assets]") {
    const s32 level = GENERATE(1, 99);
    const std::string name = GENERATE("POUNDL", "POUNDR");
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    SkorneScene test(level);
    const auto& move = test.stock().data.moves()[*test.stock().data.moveNamed(name)];
    test.forceMove(name, static_cast<f32>(move.frameStart));
    const auto* damage = test.stock().data.damage(move.damage0);
    REQUIRE(damage);
    REQUIRE(damage->type == AttackDefinition::kRing);
    REQUIRE(damage->maxDistance == 15);
    const auto* cue = test.stock().data.sound(damage->sound);
    REQUIRE(cue);
    CHECK(cue->tree == (name == "POUNDL" ? "BOSSATK6FX" : "BOSSATK7FX"));
    CHECK(cue->soundFormat == (name == "POUNDL" ? "S_SKORN1ATTCK6" : "S_SKORN1ATTCK7"));
    CHECK((cue->flags & 2U) != 0);
    const auto hand = test.scene.bosses().nodeTransform(move.colnode);
    REQUIRE(hand);
    const Vec3 centre{(*hand)[3]};

    const auto supported =
        test.groundedNear(centre, damage->maxDistance, test.stock().data.rules().areaHalfHeight);
    CAPTURE(centre.x, centre.y, centre.z);
    REQUIRE(supported);
    const Vec3 feet = *supported;
    REQUIRE(test.scene.relocate(feet));
    const auto health = test.scene.liveSave(0)->progress().health;
    if constexpr (GDL_LEGENDS_AUDIO) {

        test.imported->playSounds(output, feet);
        test.imported->stopSounds();
        output.stopAll();
    }
    bool knocked = false;
    bool visible = false;
    bool shook = false;
    bool sounded = false;
    for (int tick = 0; tick < 120; ++tick) {
        test.step();
        const auto& player = test.scene.participants().front();
        knocked |= player.reaction == PlayerDeed::FallBack ||
                   player.reaction == PlayerDeed::FallForward || test.scene.animator(0)->floored();
        for (usize i = 0; i < test.scene.combat().effects().count() && !visible; ++i) {
            const auto& effect = test.scene.combat().effects().effect(i);
            if (effect.name == cue->tree) {
                visible = test.visiblySubmits(effect);
            }
        }
        const auto baseCamera = test.imported->camera();
        REQUIRE(baseCamera);
        const auto shown = test.scene.viewCamera();
        shook |= glm::distance(baseCamera->position, shown.position) > .01f ||
                 std::abs(baseCamera->yaw - shown.yaw) > .0001f ||
                 std::abs(baseCamera->pitch - shown.pitch) > .0001f;
        if constexpr (GDL_LEGENDS_AUDIO) {
            test.imported->playSounds(output, feet);
            sounded |= output.voiceCount() > 0;
            std::array<f32, 1600> samples{};
            mixer.mix(samples);
            output.update();
        }
    }
    CAPTURE(feet.x, feet.y, feet.z, health, test.scene.liveSave(0)->progress().health);
    CHECK(test.scene.liveSave(0)->progress().health <= health - 20);
    CHECK(knocked);
    CHECK(visible);
    CHECK(shook);
    if constexpr (GDL_LEGENDS_AUDIO) {
        CHECK(sounded);
    }
}

TEST_CASE("Skorne naturally selects a damaging ground punch after the complete entrance",
          "[legends][native-skorn-gameplay][native-skorn-entry][assets]") {
    const std::string name = "POUNDR";
    SkorneScene test(1, false);
    const auto& bosses = test.scene.bosses();
    for (int tick = 0; tick < 1800 && bosses.fighter().moveType() != MoveDefinition::kReady;
         ++tick) {
        test.step();
    }
    REQUIRE(bosses.fighter().moveType() == MoveDefinition::kReady);
    REQUIRE(bosses.view().awake);
    const auto state = test.bossState();
    const auto& stock = test.stock();
    const Mat4 root = glm::scale(
        glm::rotate(glm::translate(Mat4{1}, state.position + Vec3{0, stock.data.floorOffset(), 0}),
                    state.yaw, Vec3{0, 1, 0}),
        Vec3{state.scale * state.shrink});
    const Vec3 origin{root * Vec4{stock.data.originOffset(), 1}};
    const auto& move = stock.data.moves()[*stock.data.moveNamed(name)];
    const auto* damage = stock.data.damage(move.damage0);
    REQUIRE(damage);
    const auto* cue = stock.data.sound(damage->sound);
    REQUIRE(cue);
    const auto sequence = stock.tree->findSequence(move.anim);
    const auto wrist = stock.tree->findNode(move.colnode, kCombatantNodeNameLength);
    REQUIRE(sequence);
    REQUIRE(wrist);

    TreePose pose;
    pose.evaluate(*stock.tree, *sequence, static_cast<f32>(move.frameStart));
    const Vec3 centre{(root * pose.matrices()[*wrist])[3]};
    const auto feet = test.groundedNear(
        centre, damage->maxDistance, stock.data.rules().areaHalfHeight, [&](const Vec3& point) {
            const auto delta = point - origin;
            const f32 distance = glm::length(Vec2{delta.x, delta.z});

            return distance > 26 && distance < 34 &&
                   move.target.allows(distance, std::atan2(delta.x, delta.z) - state.yaw, 0);
        });
    CAPTURE(name, centre.x, centre.y, centre.z);
    REQUIRE(feet);
    REQUIRE(test.scene.relocate(*feet));
    const auto health = test.scene.liveSave(0)->progress().health;
    bool selected = false;
    bool knocked = false;
    bool visible = false;
    bool waveBorn = false;
    bool damaged = false;
    auto punchHealth = health;
    const MoveDefinition* active = nullptr;
    const CombatEffectDefinition* activeCue = nullptr;
    std::string chosen;
    std::string previous;
    std::string history;
    for (int tick = 0; tick < 600; ++tick) {
        const auto beforeHealth = test.scene.liveSave(0)->progress().health;
        test.step();
        const bool entered = bosses.moveName() != previous;
        if (entered) {
            previous = bosses.moveName();
            if (!history.empty()) {
                history += ',';
            }
            history += previous;
        }
        if ((bosses.moveName() == "POUNDL" || bosses.moveName() == "POUNDR") && entered) {
            selected = true;
            chosen = bosses.moveName();
            active = &stock.data.moves()[*stock.data.moveNamed(chosen)];
            const auto* harm = stock.data.damage(active->damage0);
            REQUIRE(harm);
            activeCue = stock.data.sound(harm->sound);
            REQUIRE(activeCue);
            punchHealth = test.scene.liveSave(0)->progress().health;
            waveBorn = visible = knocked = false;
        }
        for (usize i = 0; i < test.scene.combat().effects().count() && !visible &&
                          activeCue != nullptr && bosses.moveName() == chosen;
             ++i) {
            const auto& effect = test.scene.combat().effects().effect(i);
            if (effect.name == activeCue->tree) {
                if (!waveBorn) {
                    CHECK(bosses.moveName() == chosen);
                    const auto impact = test.bossState();
                    CHECK(impact.player.frame >= static_cast<f32>(active->frameStart));
                    CHECK(impact.player.frame < static_cast<f32>(active->frameStart + 1));
                    waveBorn = true;
                }
                visible = test.visiblySubmits(effect);
            }
        }
        if (waveBorn && bosses.moveName() == chosen &&
            test.scene.liveSave(0)->progress().health <= beforeHealth - 20) {

            CHECK(test.scene.liveSave(0)->progress().health <= punchHealth - 20);
            const auto& player = test.scene.participants().front();
            knocked = player.reaction == PlayerDeed::FallBack ||
                      player.reaction == PlayerDeed::FallForward ||
                      test.scene.animator(0)->floored();
            damaged = true;
            break;
        }
    }
    CAPTURE(chosen, history, feet->x, feet->y, feet->z, health, punchHealth,
            test.scene.liveSave(0)->progress().health);
    CHECK(selected);
    CHECK((chosen == "POUNDL" || chosen == "POUNDR"));
    CHECK(waveBorn);
    CHECK(damaged);
    CHECK(knocked);
    CHECK(visible);
}

TEST_CASE("Skorne releases a captured player back onto the native arena",
          "[legends][native-skorn-gameplay][native-capture][assets]") {
    SkorneScene test;
    const auto& move = test.stock().data.moves()[*test.stock().data.moveNamed("GRAB")];
    const auto* damage = test.stock().data.damage(move.damage0);
    REQUIRE(damage);
    REQUIRE(damage->type == AttackDefinition::kGrab);
    REQUIRE(move.frameStart == 12);
    REQUIRE(move.frameEnd == 15);
    REQUIRE(damage->offset == Vec3{0, -3, 0});
    std::optional<Vec3> feet;
    Vec3 centre{0};
    for (s32 frame = move.frameStart; frame <= move.frameEnd; ++frame) {
        test.forceMove("GRAB", static_cast<f32>(frame));
        const auto hand = test.scene.bosses().nodeTransform(move.colnode);
        REQUIRE(hand);
        centre = Vec3{(*hand)[3]} + damage->offset * test.scene.bosses().fighter().scale();
        feet = test.groundedNear(centre, damage->maxDistance, damage->maxDistance);
        if (feet) {
            break;
        }
    }
    CAPTURE(centre.x, centre.y, centre.z);
    REQUIRE(feet);

    test.forceMove("GRAB", static_cast<f32>(move.frameStart - 1));
    REQUIRE(test.scene.relocate(*feet));
    bool held = false;
    bool released = false;
    for (int tick = 0; tick < 600; ++tick) {
        test.step();
        const auto& capture = test.scene.participants().front().capture;
        if (!held && capture.held()) {
            const auto saved = test.bossState();
            CHECK(saved.player.frame >= move.frameStart);
            CHECK(saved.player.frame <= move.frameEnd);
        }
        held |= capture.held();
        if (held && !capture.active()) {
            released = true;
            break;
        }
    }
    const auto position = test.scene.actor(0)->position();
    CAPTURE(feet->x, feet->y, feet->z, position.x, position.y, position.z);
    REQUIRE(held);
    REQUIRE(released);
    CHECK(test.world.collision().floorAt(position, 1, 1).has_value());
    CHECK(glm::length(Vec2{position.x - feet->x, position.z - feet->z}) < 3);

    for (int tick = 0; tick < 120; ++tick) {
        test.step();
        REQUIRE_FALSE(test.scene.participants().front().capture.active());
        const auto settled = test.scene.actor(0)->position();
        CAPTURE(tick, settled.x, settled.y, settled.z);
        REQUIRE(std::isfinite(settled.x));
        REQUIRE(std::isfinite(settled.y));
        REQUIRE(std::isfinite(settled.z));
        const auto support = test.world.collision().floorAt(settled, 1, 1);
        REQUIRE(support);
        CHECK(settled.y == Approx(support->y).margin(.001f));
        CHECK(glm::length(Vec2{settled.x - feet->x, settled.z - feet->z}) < 3);
    }
}
TEST_CASE("Skorne roar visuals accompany the stretch through the real scene",
          "[legends][native-skorn-render][native-skorn-gameplay][assets]") {
    SkorneScene test;
    const auto& stock = test.stock();
    const auto move = stock.data.moveNamed("ROAR");
    REQUIRE(move);
    const auto& definition = stock.data.moves()[*move];
    REQUIRE(definition.soundFrame == 20);
    const auto* cue = stock.data.sound(definition.sound);
    REQUIRE(cue);
    REQUIRE(cue->tree == "BOSSROARFX");
    const auto findRoar = [&]() -> const EffectTrees::Effect* {
        for (usize i = 0; i < test.scene.combat().effects().count(); ++i) {
            const auto& effect = test.scene.combat().effects().effect(i);
            if (effect.name == "BOSSROARFX") {
                return &effect;
            }
        }
        return nullptr;
    };
    REQUIRE(findRoar() == nullptr);
    test.forceMove("ROAR");
    s32 bornAt = -1;
    s32 visibleAt = -1;
    bool submittedVisible = false;
    u32 instance = 0;
    for (s32 tick = 1; tick <= 60; ++tick) {
        test.step();
        const auto* effect = findRoar();
        if (effect == nullptr) {
            continue;
        }
        if (bornAt < 0) {
            bornAt = tick;
            instance = effect->id;
            CHECK(effect->archive == &stock.archive);
            REQUIRE(effect->tree);
            CHECK(effect->tree->name == "BOSSROARFX");
            CHECK(effect->player.frame() <= 1);
        }
        CHECK(effect->id == instance);
        test.device.draws.clear();
        test.scene.render(test.device, Mat4{1}, 640, 448);
        const auto sceneDraws = test.device.draws;
        test.device.draws.clear();
        const auto camera = CameraFrame::at({0, 40, -40});
        const auto matrices = effect->pose.drawMatrices(effect->transform(), camera);
        effect->model->draw(test.device, Mat4{1}, Mat4{1}, {}, matrices, nullptr,
                            effect->opacity());
        for (const auto& draw : test.device.draws) {
            const auto* texture = dynamic_cast<const test::FakeTexture*>(draw.texture);
            REQUIRE(texture);
            bool opaqueTexel = false;
            for (usize alpha = 3; alpha < texture->pixels.size(); alpha += 4) {
                opaqueTexel |= texture->pixels[alpha] > 2;
            }
            if (!opaqueTexel || draw.vertices.empty()) {
                continue;
            }
            if (visibleAt < 0) {
                visibleAt = tick;
            }
            submittedVisible |= std::ranges::any_of(sceneDraws, [&](const auto& actual) {
                return actual.texture == draw.texture && !actual.vertices.empty();
            });
        }
    }

    CAPTURE(bornAt, visibleAt);
    REQUIRE(bornAt >= 39);
    REQUIRE(bornAt <= 41);
    REQUIRE(findRoar());
    CHECK(findRoar()->player.frame() > 0);

    CHECK(visibleAt >= bornAt);
    CHECK(visibleAt <= bornAt + 4);
    CHECK(submittedVisible);

    test.device.draws.clear();
    const auto& shown = *findRoar();
    const auto camera = CameraFrame::at({0, 40, -40});
    const auto matrices = shown.pose.drawMatrices(shown.transform(), camera);
    shown.model->draw(test.device, Mat4{1}, Mat4{1}, {}, matrices, nullptr, shown.opacity());
    REQUIRE_FALSE(test.device.draws.empty());
    std::set<const Texture*> nativeTextures;
    for (const auto& draw : test.device.draws) {
        nativeTextures.insert(draw.texture);
    }
    test.device.draws.clear();
    test.scene.render(test.device, Mat4{1}, 640, 448);
    CHECK(std::ranges::any_of(test.device.draws, [&](const auto& draw) {
        return nativeTextures.contains(draw.texture) && !draw.vertices.empty();
    }));
    for (s32 tick = 0; tick < 30; ++tick) {
        test.step();
    }
    CHECK(findRoar() == nullptr);
}
