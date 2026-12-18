#include <algorithm>
#include <cmath>
#include <memory>
#include <string_view>

#include "engine/audio/AudioMixer.h"

#include "FakeRenderDevice.h"
#include "NativeOnlinePlayFixture.h"
#include "game/level/LevelCatalog.h"
#include "game/netplay/OnlinePair.h"
#include "game/netplay/OnlineParty.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/players/PlayerActor.h"

namespace {
TEST_CASE("native online local pause fences only the owned device while agreed ticks continue",
          "[native-online-play][native-pause][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    pair->settle();
    REQUIRE_FALSE(pair->host.pause(kGuestDevice));
    CHECK(pair->host.pausedDevices() == 0);
    REQUIRE(pair->host.pause(kHostDevice));
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Paused);
    CHECK(pair->host.pausedDevices() == 1U << static_cast<u32>(kHostDevice));
    CHECK(pair->guest.pausedDevices() == 0);
    const auto before = pair->host.simulatedTick();
    u32 checked = 0;
    for (u32 frame = 0; frame < 50; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].move = {{1, 0}, 1};
        first[kHostDevice].attack = true;
        second[kGuestDevice].move = {{-1, 0}, 0.5f};
        pair->step(first, second);
        if (frame > 10) {
            for (const auto* play : {&pair->host, &pair->guest}) {
                const auto* stopped = play->scene()->actor(kSeats[0]);
                const auto* moving = play->scene()->actor(kSeats[1]);
                REQUIRE(stopped);
                REQUIRE(moving);
                CHECK_FALSE(stopped->moving());
                CHECK(moving->moving());
                ++checked;
            }
        }
    }
    CHECK(checked > 0);
    CHECK(pair->host.simulatedTick() >= before + 40);
    REQUIRE(pair->host.resume(kHostDevice));
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->host.pausedDevices() == 0);
    CHECK_FALSE(pair->host.resume(kHostDevice));
}

TEST_CASE("online rumble reaches only this machine's unpaused devices",
          "[native-online-play][rumble][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, 1, true);
    pair->settle();
    REQUIRE(pair->hostParty.device(pair->hostSession, kSeats[0]) == kHostDevice);
    REQUIRE(pair->hostParty.device(pair->hostSession, kSecondHostSeat) == kSecondHostDevice);

    const auto presentEverySeat = [&] {
        pair->hostHaptics.pulses.clear();
        pair->guestHaptics.pulses.clear();
        for (const auto* play : {&pair->host, &pair->guest}) {
            for (const u8 seat : {kSeats[0], kSecondHostSeat, kSeats[1]}) {
                REQUIRE(play->scene()->dispatchOutput(presented(seat)));
            }
        }
    };
    const auto damage = [](s32 device) {
        return rumble(device, kRumbleFrames, ControlFeedback::Damage);
    };
    presentEverySeat();
    CHECK(rumbles(pair->hostHaptics) ==
          std::vector<std::string>{damage(kHostDevice), damage(kSecondHostDevice)});
    CHECK(rumbles(pair->guestHaptics) == std::vector<std::string>{damage(kGuestDevice)});

    const s32 stopsBeforePause = pair->hostHaptics.stops;
    REQUIRE(pair->host.pause(kHostDevice));
    CHECK(pair->hostHaptics.stops == stopsBeforePause + 1);
    presentEverySeat();
    CHECK(rumbles(pair->hostHaptics) == std::vector<std::string>{damage(kSecondHostDevice)});
    CHECK(rumbles(pair->guestHaptics) == std::vector<std::string>{damage(kGuestDevice)});
    REQUIRE(pair->host.resume(kHostDevice));
    presentEverySeat();
    CHECK(rumbles(pair->hostHaptics) ==
          std::vector<std::string>{damage(kHostDevice), damage(kSecondHostDevice)});

    const s32 stopsBeforeClose = pair->hostHaptics.stops;
    pair->host.close();
    CHECK(pair->hostHaptics.stops == stopsBeforeClose + 3);
    pair->host.close();
    CHECK(pair->hostHaptics.stops == stopsBeforeClose + 3);
}

TEST_CASE(
    "online console permission routes guest mutations to its canonical seat and revokes requests",
    "[native-online-play][online-console][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    pair->settle();
    auto& host = pair->hostSession.match();
    auto& guest = pair->guestSession.match();
    CHECK_FALSE(host.consolePermissions());
    CHECK_FALSE(guest.consolePermissions());
    CHECK_FALSE(guest.setConsolePermissions(true));
    CHECK_FALSE(guest.requestConsole({kSeats[1], "get gold 321"}));
    REQUIRE(host.setConsolePermissions(true));
    for (u32 frame = 0; frame < 10 && !guest.consolePermissions(); ++frame) {
        pair->step();
    }
    REQUIRE(guest.consolePermissions());
    CHECK_FALSE(guest.requestConsole({kSeats[0], "get gold 999"}));
    CHECK_FALSE(guest.requestConsole({kSeats[1], "console_permissions 0"}));

    const s32 hostGold = pair->host.scene()->actor(kSeats[0])->save().gold;
    const s32 guestGold = pair->guest.scene()->actor(kSeats[1])->save().gold;
    const usize placed = pair->host.world()->placedItems().size();
    REQUIRE(guest.requestConsole({kSeats[1], "get gold 321"}));
    REQUIRE(guest.requestConsole({kSeats[1], "god"}));
    REQUIRE(guest.requestConsole({kSeats[1], "spawn item KEY"}));
    for (u32 frame = 0; frame < 60; ++frame) {
        pair->step();
    }
    for (const auto* play : {&pair->host, &pair->guest}) {
        REQUIRE(play->scene());
        CHECK(play->scene()->actor(kSeats[0])->save().gold == hostGold);
        CHECK(play->scene()->actor(kSeats[1])->save().gold == guestGold + 321);
        CHECK_FALSE(play->scene()->cheats(kSeats[0]).god);
        CHECK(play->scene()->cheats(kSeats[1]).god);
        CHECK(play->world()->placedItems().size() == placed + 1);
    }
    CHECK(pair->host.takeConsoleReplies().empty());
    CHECK(pair->guest.takeConsoleReplies() ==
          std::vector<std::string>{"Got 321 gold", "god on", "Dropped KEY"});
    CHECK(pair->guest.takeConsoleReplies().empty());

    pair->guest.consoleCapture(true);
    const auto tick = pair->host.simulatedTick();
    SessionInputs::Frame first;
    SessionInputs::Frame second;
    first[kHostDevice].move = {{1, 0}, 0.5f};
    second[kGuestDevice].move = {{-1, 0}, 0.5f};
    for (u32 frame = 0; frame < 30; ++frame) {
        pair->step(first, second);
    }
    CHECK(pair->host.simulatedTick() > tick + 20);
    CHECK(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->host.scene()->actor(kSeats[0])->moving());
    CHECK_FALSE(pair->host.scene()->actor(kSeats[1])->moving());
    CHECK_FALSE(pair->guest.scene()->actor(kSeats[1])->moving());
    pair->guest.consoleCapture(false);

    REQUIRE(guest.requestConsole({kSeats[1], "notarget"}));
    pair->guestSession.update(0);
    pair->hostSession.update(0);
    REQUIRE(host.setConsolePermissions(false));
    for (u32 frame = 0; frame < 60; ++frame) {
        pair->step();
    }
    CHECK_FALSE(guest.consolePermissions());
    CHECK_FALSE(guest.requestConsole({kSeats[1], "god"}));
    CHECK_FALSE(pair->host.scene()->cheats(kSeats[1]).noTarget);
    CHECK_FALSE(pair->guest.scene()->cheats(kSeats[1]).noTarget);
    CHECK(pair->guest.takeConsoleReplies().empty());

    CHECK(pair->guest.scene()->cheats(kSeats[1]).god);
    REQUIRE(host.requestConsole({kSeats[0], "get gold 27"}));
    for (u32 frame = 0; frame < 30; ++frame) {
        pair->step();
    }
    CHECK(pair->host.scene()->actor(kSeats[0])->save().gold == hostGold + 27);
    CHECK(pair->guest.scene()->actor(kSeats[0])->save().gold == hostGold + 27);
    CHECK(pair->host.takeConsoleReplies().size() == 1);
    CHECK(pair->guest.takeConsoleReplies().empty());
}

TEST_CASE("guest console travel and tower unlock share the confirmed online load boundary",
          "[native-online-play][online-console][native-travel][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false);
    pair->settle();
    REQUIRE(pair->hostSession.match().setConsolePermissions(true));
    for (u32 frame = 0; frame < 10 && !pair->guestSession.match().consolePermissions(); ++frame) {
        pair->step();
    }
    REQUIRE(pair->guestSession.match().consolePermissions());
    const auto travel = [&](std::string_view line, std::string_view destination) {
        const auto epoch = pair->hostSession.match().context().epoch;
        REQUIRE(pair->guestSession.match().requestConsole({kSeats[1], std::string{line}}));
        for (u32 frame = 0; frame < 3600; ++frame) {
            pair->step();
            if (pair->hostSession.match().context().epoch > epoch &&
                pair->guestSession.match().context().epoch > epoch &&
                pair->host.phase() == NativeOnlinePlay::Phase::Playing &&
                pair->guest.phase() == NativeOnlinePlay::Phase::Playing) {
                break;
            }
        }
        REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
        REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
        const auto& context = pair->hostSession.match().context();
        REQUIRE(context.epoch > epoch);
        CHECK(context.sourceEpoch == epoch);
        CHECK(context.sourceTick > 0);
        CHECK(context == pair->guestSession.match().context());
        REQUIRE(pair->host.world());
        REQUIRE(pair->guest.world());
        CHECK(pair->host.world()->ref().name == destination);
        CHECK(pair->guest.world()->ref().name == destination);
        CHECK(pair->host.shopScene() == nullptr);
        CHECK(pair->guest.shopScene() == nullptr);
        CHECK(pair->hostSession.match().consolePermissions());
        CHECK(pair->guestSession.match().consolePermissions());
        pair->settle();
    };
    REQUIRE(pair->guestSession.match().requestConsole({kSeats[1], "god"}));
    for (u32 frame = 0; frame < 30; ++frame) {
        pair->step();
    }
    travel("goto G1", "G1");
    const auto* hostParent = pair->host.scene();
    const auto* guestParent = pair->guest.scene();
    CHECK(hostParent->cheats(kSeats[1]).god);
    CHECK(guestParent->cheats(kSeats[1]).god);
    travel("goto S4", "S4");
    CHECK(pair->hostSession.match().context().transition == MatchTransition::SecretEnter);
    CHECK(pair->host.scene() != hostParent);
    CHECK(pair->guest.scene() != guestParent);
    CHECK(pair->host.scene()->cheats(kSeats[1]).god);
    CHECK(pair->guest.scene()->cheats(kSeats[1]).god);
    REQUIRE(pair->guestSession.match().requestConsole({kSeats[1], "god"}));
    REQUIRE(pair->guestSession.match().requestConsole({kSeats[1], "notarget"}));
    for (u32 frame = 0; frame < 30; ++frame) {
        pair->step();
    }
    travel("goto S1", "S1");
    CHECK(pair->hostSession.match().context().transition == MatchTransition::Travel);
    for (const auto* play : {&pair->host, &pair->guest}) {
        CHECK_FALSE(play->scene()->cheats(kSeats[1]).god);
        CHECK(play->scene()->cheats(kSeats[1]).noTarget);
    }
    travel("goto G1", "G1");
    CHECK(pair->hostSession.match().context().transition == MatchTransition::SecretReturn);
    CHECK_FALSE(pair->hostSession.match().context().challengeWon);
    CHECK(pair->host.scene() == hostParent);
    CHECK(pair->guest.scene() == guestParent);
    for (const auto* play : {&pair->host, &pair->guest}) {
        CHECK_FALSE(play->scene()->consoleTravelRequest());
        CHECK_FALSE(play->scene()->secretTravel());
        CHECK_FALSE(play->scene()->cheats(kSeats[1]).god);
        CHECK(play->scene()->cheats(kSeats[1]).noTarget);
    }
    const auto returnedEpoch = pair->hostSession.match().context().epoch;
    for (u32 frame = 0; frame < 30; ++frame) {
        pair->step();
    }
    CHECK(pair->hostSession.match().context().epoch == returnedEpoch);
    CHECK(pair->guestSession.match().context().epoch == returnedEpoch);

    travel("goto S4", "S4");
    travel("goto G2", "G2");
    CHECK(pair->hostSession.match().context().transition == MatchTransition::Travel);
    travel("goto tower", "L1");
    travel("unlock_tower", "L1");
    for (const auto* play : {&pair->host, &pair->guest}) {
        for (const auto seat : kSeats) {
            REQUIRE(play->scene()->actor(seat));
            const auto& relics = play->scene()->actor(seat)->save().progress().relics;
            CHECK(relics.runeCount() == Relics::kRuneCount);
            CHECK(relics.pendingRunes == 0);
            CHECK(relics.pendingShards == 0);
        }
    }
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK(pair->guestStore.autoSaves == 0);
    CHECK(pair->hostUnlocks.masks.empty());
    CHECK(pair->guestUnlocks.masks.empty());
}

TEST_CASE("shipping native online predicts local movement before delayed peer inputs arrive",
          "[native-online-play][native-rollback-online][native-latency][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", true);
    pair->settle();
    pair->synchronize();
    const auto epoch = pair->hostSession.match().context().epoch;
    for (const auto* play : {&pair->host, &pair->guest}) {
        for (const auto& player : play->scene()->participants()) {
            REQUIRE(player.figure);
            REQUIRE_FALSE(player.figure->animator().entering());
            REQUIRE(player.figure->animator().moveScale() > 0);
        }
    }
    REQUIRE(pair->host.scene()->recordedAudioEpoch() == epoch);
    REQUIRE(pair->guest.scene()->recordedAudioEpoch() == epoch);
    pair->hostWire.latency = pair->guestWire.latency = 4;
    usize hostAudio = 0;
    usize guestAudio = 0;
    const SoundPlayer::Capture captureHost(&pair->hostSounds, [&](const auto&) { ++hostAudio; });
    const SoundPlayer::Capture captureGuest(&pair->guestSounds, [&](const auto&) { ++guestAudio; });
    std::optional<u32> locallyMoving;
    std::optional<u32> remotelyMoving;
    u64 largestSpeculation = 0;
    for (u32 frame = 0; frame < 120; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        if (frame >= 12) {
            first[kHostDevice].move = {{frame % 24 < 12 ? 1.0f : -1.0f, 0}, 0.5f};
        }
        second[kGuestDevice].move = {{frame % 20 < 10 ? -1.0f : 1.0f, 0}, 0.5f};
        if (frame >= 20) {
            first[kHostDevice].attack = second[kGuestDevice].attack = frame % 20 < 10;
            first[kHostDevice].attackPressed = second[kGuestDevice].attackPressed = frame % 20 == 0;
        }
        pair->step(first, second);
        if (!locallyMoving && pair->guest.scene()->actor(kSeats[1])->moving()) {
            locallyMoving = frame;
        }
        if (!remotelyMoving && pair->host.scene()->actor(kSeats[1])->moving()) {
            remotelyMoving = frame;
        }
        for (const auto* play : {&pair->host, &pair->guest}) {
            REQUIRE(play->confirmedTick() <= play->simulatedTick());
            const u64 speculative = play->simulatedTick() - play->confirmedTick();
            largestSpeculation = std::max(largestSpeculation, speculative);
            CHECK(speculative <= RollbackInputs::kPredictionTicks);
            CHECK(play->rollbackStatistics().maxReplay <= RollbackInputs::kPredictionTicks);
        }

        std::array<f32, 1600> mixed{};
        pair->hostMixer.mix(mixed);
        pair->guestMixer.mix(mixed);
        pair->hostSounds.update();
        pair->guestSounds.update();
    }
    REQUIRE(locallyMoving);
    REQUIRE(remotelyMoving);
    INFO("local motion application frame=" << *locallyMoving
                                           << " remote presentation frame=" << *remotelyMoving);
    CHECK(*locallyMoving <= pair->guestSession.match().context().inputLead + 1U);
    CHECK(*locallyMoving < *remotelyMoving);
    CHECK(largestSpeculation >= 2);
    CHECK(pair->host.rollbackStatistics().corrections > 0);
    CHECK(pair->guest.rollbackStatistics().corrections > 0);
    CHECK(hostAudio > 0);
    CHECK(guestAudio > 0);
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK(pair->guestStore.autoSaves == 0);
    CHECK(pair->hostUnlocks.masks.empty());
    CHECK(pair->guestUnlocks.masks.empty());
    pair->hostWire.latency = pair->guestWire.latency = 0;
    for (u32 frame = 0; frame < 60; ++frame) {
        pair->step();
    }
    REQUIRE(pair->hostSession.match().nativeAgreement());
    REQUIRE(pair->guestSession.match().nativeAgreement());
    CHECK_FALSE(pair->hostSession.match().nativeAgreement()->failed());
    CHECK_FALSE(pair->guestSession.match().nativeAgreement()->failed());
    CHECK(pair->hostSession.match().nativeAgreement()->agreedTick() >= 120);
    CHECK(pair->guestSession.match().nativeAgreement()->agreedTick() >= 120);
}

TEST_CASE("shipping correction admits current local input without an extra application update",
          "[native-online-play][native-pending-input][native-latency][assets]") {
    const u8 delay = GENERATE(u8{0}, u8{1});
    NativeCommandTrace published;
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, delay);
    pair->settle();
    pair->synchronize();
    pair->guestWire.beforeSend = [&](std::span<const u8> bytes, auto) {
        published.observe(bytes, pair->guestSession.match().localPeer());
        return PeerTransport::SendResult::Sent;
    };
    pair->hostWire.latency = pair->guestWire.latency = 3;
    u32 checkedCorrections = 0;
    for (u32 frame = 0; frame < 72; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].move = {{frame % 4 < 2 ? 1.0f : -1.0f, 0}, 0.5f};
        second[kGuestDevice].move = {{frame % 2 == 0 ? -1.0f : 1.0f, 0}, 0.5f};
        const auto latest = published.latest(kSeats[1]);
        const auto nextSample = pair->guest.simulatedTick() + 1 + delay;
        const auto before = pair->guest.rollbackStatistics().corrections;

        pair->step(first, second);
        if (pair->guest.rollbackStatistics().corrections != before && nextSample > latest) {
            CAPTURE(delay, frame, nextSample, latest);
            const auto& seat = published.seats[kSeats[1]];
            REQUIRE(seat.contains(nextSample));
            CHECK(seat.at(nextSample).direction == second[kGuestDevice].move.direction);
            CHECK(seat.at(nextSample).magnitude == second[kGuestDevice].move.magnitude);
            if (delay == 0) {
                CHECK(pair->guest.simulatedTick() >= nextSample);
            }
            ++checkedCorrections;
        }
    }
    CHECK(checkedCorrections >= 8);
    pair->hostWire.latency = pair->guestWire.latency = 0;
    for (u32 frame = 0; frame < 30; ++frame) {
        pair->step();
    }
    REQUIRE(pair->guestSession.match().nativeAgreement());
    CHECK_FALSE(pair->guestSession.match().nativeAgreement()->failed());
    pair->guestWire.beforeSend = {};
}

TEST_CASE("shipping renders predicted local movement with only the native interpolation interval",
          "[native-online-play][native-latency][native-visible-input][assets]") {
    const u8 delay = GENERATE(u8{0}, u8{1});
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, delay);
    pair->settle();
    pair->synchronize();
    pair->hostWire.latency = pair->guestWire.latency = 4;
    const auto* scene = pair->guest.scene();
    REQUIRE(scene);
    const auto local =
        std::ranges::find(scene->participants(), kSeats[1],
                          [](const PlayerRuntime& player) { return player.actor.player(); });
    REQUIRE(local != scene->participants().end());
    REQUIRE(local->figure);
    REQUIRE_FALSE(local->transport.active());
    REQUIRE_FALSE(local->capture.body());
    const Vec3 initial = local->actor.position();
    const Vec3 remoteInitial = pair->host.scene()->actor(kSeats[1])->position();
    WorldCamera previousCamera;
    std::optional<u32> movementFrame;
    for (u32 frame = 0; frame < 3; ++frame) {
        SessionInputs::Frame input;
        input[kGuestDevice].move = {{-1, 0}, 0.5f};
        previousCamera = scene->viewCamera();
        pair->step({}, input);
        if (local->actor.position() != initial) {
            movementFrame = frame;
            break;
        }
    }
    REQUIRE(movementFrame);
    CHECK(*movementFrame <= delay + 1U);

    CHECK(pair->host.scene()->actor(kSeats[1])->position() == remoteInitial);
    CHECK(pair->guest.simulatedTick() > pair->guest.confirmedTick());
    REQUIRE(local->previous.continuous);
    REQUIRE(local->previous.position == initial);
    REQUIRE(local->figure->animationRevision() != local->previous.animationRevision);
    const Vec3 current = local->actor.position();
    const auto currentCamera = scene->viewCamera();
    const auto nativeTick = pair->guest.simulatedTick();
    const auto corrections = pair->guest.rollbackStatistics().corrections;
    const auto worn = PowerupEffects::of(local->actor.save().progress().inventory);
    test::FakeRenderDevice reference;
    pair->guestDevice.recordDraws = true;

    const auto samePositions = [](const test::RecordedDraw& a, const test::RecordedDraw& b) {
        return a.texture == b.texture && a.vertices.size() == b.vertices.size() &&
               std::ranges::equal(a.vertices, b.vertices, {}, &ImmediateVertex::position,
                                  &ImmediateVertex::position);
    };
    for (const f32 alpha : {0.0f, 0.5f, 1.0f}) {
        CAPTURE(delay, *movementFrame, alpha);
        pair->guestDevice.draws.clear();
        pair->draw(pair->guest, pair->guestDevice, alpha);
        REQUIRE_FALSE(pair->guestDevice.draws.empty());

        const Vec3 position = glm::mix(initial, current, alpha);
        const f32 yaw = local->previous.yaw +
                        std::remainder(local->actor.yaw() - local->previous.yaw, kTwoPi) * alpha;
        const Mat4 base = glm::rotate(glm::translate(Mat4{1}, position), yaw, Vec3{0, 1, 0});
        const Mat4 body = PlayerFigure::bodyPlacement(base, local->actor.save(), worn);
        const auto camera = currentCamera.interpolate(previousCamera, alpha);
        const auto frame = CameraFrame::of(camera);
        const Mat4 clip =
            camera.clipTransform(pair->guestConfig.horizontalFovRadians(), 1280, 720, Mat4{1});
        reference.draws.clear();
        local->figure->draw(reference, clip, body, scene->world()->lighting(), 1,
                            local->move.weaponHidden(), &frame, alpha);
        REQUIRE_FALSE(reference.draws.empty());
        for (const auto& expected : reference.draws) {
            REQUIRE_FALSE(expected.vertices.empty());
            const auto actual =
                std::ranges::find_if(pair->guestDevice.draws, [&](const auto& draw) {
                    return samePositions(draw, expected);
                });
            REQUIRE(actual != pair->guestDevice.draws.end());
            CHECK(actual->transform == clip);
        }

        const auto predicted = reference.draws;
        const Mat4 oldBase = glm::rotate(glm::translate(Mat4{1}, initial), yaw, Vec3{0, 1, 0});
        reference.draws.clear();
        local->figure->draw(
            reference, clip, PlayerFigure::bodyPlacement(oldBase, local->actor.save(), worn),
            scene->world()->lighting(), 1, local->move.weaponHidden(), &frame, alpha);
        REQUIRE(reference.draws.size() == predicted.size());
        CHECK(samePositions(reference.draws.front(), predicted.front()) == (alpha == 0));
        CHECK(pair->guest.simulatedTick() == nativeTick);
        CHECK(pair->guest.rollbackStatistics().corrections == corrections);
        CHECK(pair->host.scene()->actor(kSeats[1])->position() == remoteInitial);
    }
}

TEST_CASE("native pause discards only one local device's unpublished stalled tap",
          "[native-online-play][native-pending-input][native-pause][assets]") {
    const u8 delay = GENERATE(u8{0}, u8{1});
    NativeCommandTrace published;
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, delay, true);
    pair->settle();
    pair->synchronize();
    REQUIRE(pair->hostParty.device(pair->hostSession, kSeats[0]) == kHostDevice);
    REQUIRE(pair->hostParty.device(pair->hostSession, kSecondHostSeat) == kSecondHostDevice);
    pair->hostWire.beforeSend = [&](std::span<const u8> bytes, auto) {
        published.observe(bytes, pair->hostSession.match().localPeer());
        return PeerTransport::SendResult::Sent;
    };
    bool blocked = true;
    pair->guestWire.beforeSend = [&](std::span<const u8> bytes, auto) {
        return blocked && RollbackExchange::recognizes(bytes) ? PeerTransport::SendResult::Congested
                                                              : PeerTransport::SendResult::Sent;
    };
    u32 held = 0;
    for (u32 frame = 0; frame < 40 && held < 3; ++frame) {
        const auto before = pair->host.simulatedTick();
        SessionInputs::Frame second;
        second[kGuestDevice].move = {{-1, 0}, 0.5f};
        pair->step({}, second);
        held = pair->host.simulatedTick() == before ? held + 1 : 0;
    }
    REQUIRE(held == 3);
    const auto stalled = pair->host.simulatedTick();
    const auto lastPublished = published.latest(kSeats[0]);
    REQUIRE(lastPublished > 0);
    REQUIRE(published.latest(kSecondHostSeat) == lastPublished);
    SessionInputs::Frame taps;
    for (const auto device : {kHostDevice, kSecondHostDevice}) {
        taps[device].attack = true;
        taps[device].attackPressed = true;
    }
    pair->step(taps);
    REQUIRE(pair->host.simulatedTick() == stalled);
    REQUIRE(published.latest(kSeats[0]) == lastPublished);
    REQUIRE(pair->host.pause(kHostDevice));
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Paused);

    pair->step();
    pair->step();
    blocked = false;
    for (u32 frame = 0; frame < 40 && published.latest(kSeats[0]) == lastPublished; ++frame) {
        pair->step();
    }
    const u64 firstAfterStall = lastPublished + 1;
    REQUIRE(published.seats[kSeats[0]].contains(firstAfterStall));
    REQUIRE(published.seats[kSecondHostSeat].contains(firstAfterStall));
    const auto& paused = published.seats[kSeats[0]].at(firstAfterStall);
    const auto& continuing = published.seats[kSecondHostSeat].at(firstAfterStall);
    CHECK(paused.heldButtons == 0);
    CHECK(paused.pressedButtons == 0);
    CHECK(paused.direction == Vec2{0});
    CHECK(paused.magnitude == 0);
    CHECK_FALSE(paused.aimDirection);
    CHECK(paused.hintTopic == 0);
    CHECK(paused.hintRevision == 0);
    CHECK(continuing.held(CommandHeld::Attack));
    CHECK(continuing.pressed(CommandPress::Attack));
    CHECK(pair->host.rollbackStatistics().corrections > 0);
    REQUIRE(pair->host.resume(kHostDevice));
    for (u32 frame = 0; frame < 24; ++frame) {
        pair->step();
    }
    for (const auto& [tick, command] : published.seats[kSeats[0]]) {
        if (tick > lastPublished) {
            CHECK_FALSE(command.pressed(CommandPress::Attack));
        }
    }
    CHECK(pair->host.simulatedTick() > stalled);
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK(pair->guestStore.autoSaves == 0);
    pair->hostWire.beforeSend = {};
    pair->guestWire.beforeSend = {};
}

TEST_CASE("handing one local device's controls back leaves another's held still",
          "[native-online-play][native-pause][online-pause][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, 1, true);
    pair->settle();
    REQUIRE(pair->host.pause(kHostDevice));
    REQUIRE(pair->host.pause(kSecondHostDevice));
    REQUIRE(pair->host.resume(kHostDevice));
    CHECK(pair->host.pausedDevices() == 1U << static_cast<u32>(kSecondHostDevice));
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Paused);
    u32 checked = 0;
    for (u32 frame = 0; frame < 50; ++frame) {
        SessionInputs::Frame first;
        first[kHostDevice].move = {{1, 0}, 1};
        first[kSecondHostDevice].move = {{-1, 0}, 1};
        pair->step(first);
        if (frame > 10) {
            for (const auto* play : {&pair->host, &pair->guest}) {
                const auto* moving = play->scene()->actor(kSeats[0]);
                const auto* held = play->scene()->actor(kSecondHostSeat);
                REQUIRE(moving);
                REQUIRE(held);
                CHECK(moving->moving());
                CHECK_FALSE(held->moving());
                ++checked;
            }
        }
    }
    CHECK(checked > 0);
    CHECK(pair->host.releasingDevices() == 0);
}

TEST_CASE("controls handed back play nothing until the button that closed the menu is let go",
          "[native-online-play][native-pause][online-pause][assets]") {

    const bool rightClick = GENERATE(false, true);
    CAPTURE(rightClick);
    NativeCommandTrace published;
    auto pair = std::make_unique<NativePair>(immediateTower());
    pair->settle();
    pair->synchronize();
    pair->hostWire.beforeSend = [&](std::span<const u8> bytes, auto) {
        published.observe(bytes, pair->hostSession.match().localPeer());
        return PeerTransport::SendResult::Sent;
    };
    REQUIRE(pair->host.pause(kHostDevice));
    for (u32 frame = 0; frame < 5; ++frame) {
        pair->step();
    }

    SessionInputs::Frame closing;
    closing[kHostDevice].strongAttack = true;
    closing[kHostDevice].menu.back = !rightClick;
    closing[kHostDevice].menu.pointerBack = rightClick;
    pair->step(closing);
    const u64 handedBack = published.latest(kSeats[0]);
    REQUIRE(handedBack > 0);
    REQUIRE(pair->host.resume(kHostDevice));
    CHECK(pair->host.pausedDevices() == 0);
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    SessionInputs::Frame held;
    held[kHostDevice].strongAttack = true;
    held[kHostDevice].move = {{1, 0}, 1};
    for (u32 frame = 0; frame < 20; ++frame) {
        pair->step(held);
    }
    CHECK(pair->host.releasingDevices() == 1U << static_cast<u32>(kHostDevice));
    REQUIRE(published.latest(kSeats[0]) > handedBack);
    for (const auto& [tick, command] : published.seats[kSeats[0]]) {
        if (tick > handedBack) {
            CAPTURE(tick);
            CHECK_FALSE(command.held(CommandHeld::StrongAttack));
            CHECK(command.magnitude == 0);
        }
    }

    pair->step();
    CHECK(pair->host.releasingDevices() == 0);
    const u64 released = published.latest(kSeats[0]);
    for (u32 frame = 0; frame < 10; ++frame) {
        pair->step(held);
    }
    bool attacked = false;
    for (const auto& [tick, command] : published.seats[kSeats[0]]) {
        attacked = attacked || (tick > released && command.held(CommandHeld::StrongAttack));
    }
    CHECK(attacked);
    pair->hostWire.beforeSend = {};
}

TEST_CASE("a frame that read no controls hands none back",
          "[native-online-play][native-pause][online-pause][assets]") {

    NativeCommandTrace published;
    auto pair = std::make_unique<NativePair>(immediateTower());
    pair->settle();
    pair->synchronize();
    pair->hostWire.beforeSend = [&](std::span<const u8> bytes, auto) {
        published.observe(bytes, pair->hostSession.match().localPeer());
        return PeerTransport::SendResult::Sent;
    };
    REQUIRE(pair->host.pause(kHostDevice));
    for (u32 frame = 0; frame < 5; ++frame) {
        pair->step();
    }
    const u64 handedBack = published.latest(kSeats[0]);
    REQUIRE(handedBack > 0);
    REQUIRE(pair->host.resume(kHostDevice));
    SessionInputs::Frame held;
    held[kHostDevice].strongAttack = true;
    pair->step(held);
    const u32 latched = 1U << static_cast<u32>(kHostDevice);
    REQUIRE(pair->host.releasingDevices() == latched);
    for (u32 frame = 0; frame < 10; ++frame) {
        pair->step({}, {}, false);
    }
    CHECK(pair->host.releasingDevices() == latched);

    for (u32 frame = 0; frame < 10; ++frame) {
        pair->step(held);
    }
    CHECK(pair->host.releasingDevices() == latched);
    REQUIRE(published.latest(kSeats[0]) > handedBack);
    for (const auto& [tick, command] : published.seats[kSeats[0]]) {
        if (tick > handedBack) {
            CAPTURE(tick);
            CHECK_FALSE(command.held(CommandHeld::StrongAttack));
        }
    }
    pair->step();
    CHECK(pair->host.releasingDevices() == 0);
    pair->hostWire.beforeSend = {};
}

TEST_CASE("movement held as the controls come back plays at once",
          "[native-online-play][native-pause][online-pause][assets]") {
    NativeCommandTrace published;
    auto pair = std::make_unique<NativePair>(immediateTower());
    pair->settle();
    pair->synchronize();
    pair->hostWire.beforeSend = [&](std::span<const u8> bytes, auto) {
        published.observe(bytes, pair->hostSession.match().localPeer());
        return PeerTransport::SendResult::Sent;
    };
    REQUIRE(pair->host.pause(kHostDevice));
    for (u32 frame = 0; frame < 5; ++frame) {
        pair->step();
    }
    const u64 handedBack = published.latest(kSeats[0]);
    REQUIRE(handedBack > 0);
    REQUIRE(pair->host.resume(kHostDevice));
    SessionInputs::Frame walking;
    walking[kHostDevice].move = {{1, 0}, 1};
    for (u32 frame = 0; frame < 5; ++frame) {
        pair->step(walking);
        CHECK(pair->host.releasingDevices() == 0);
    }
    const auto& commands = published.seats[kSeats[0]];
    const auto first = commands.upper_bound(handedBack);
    REQUIRE(first != commands.end());
    CHECK(first->second.magnitude > 0);
    pair->hostWire.beforeSend = {};
}

TEST_CASE("the online tower's shop offers the rows of the shop rule the room agreed to",
          "[native-online-play][native-shop][assets]") {
    const bool expanded = GENERATE(false, true);
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, 1, false,
                                             false, false, expanded);
    const usize rows = expanded ? kExpandedShopRows : kRetailShopRows;
    for (const NativeOnlinePlay* play : {&pair->host, &pair->guest}) {
        REQUIRE(play->scene()->towerShop() != nullptr);
        CHECK(play->scene()->towerShop()->items().size() == rows);
    }
}
}
