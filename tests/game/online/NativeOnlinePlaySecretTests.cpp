#include <algorithm>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/characters/Party.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyAnimator.h"
#include "game/enemies/EnemyMind.h"
#include "game/enemies/Generators.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/ExitPortals.h"
#include "game/level/LevelCatalog.h"
#include "game/level/SecretChallenge.h"
#include "game/netplay/MatchSession.h"
#include "game/online/NativeRoom.h"
#include "game/online/NativeRoomSecrets.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::NativeRoom;
using namespace gdl::test::secret;

constexpr std::string_view kBomberParent = "D3";
constexpr u32 kPlayOnFrames = 660;
constexpr u32 kEntryFrames = 1800;
constexpr u32 kWakeFrames = 900;
constexpr u32 kCryFrames = 6;
constexpr f32 kBomberApproach = 0.5f;
constexpr usize kHandedOutSlot = 60;

enum class Finish : u8 { Coins, Clock };

void enterSecret(NativeRoom& room, const SecretExit& exit) {
    const auto before = room.epoch();
    for (u32 frame = 0; frame < kEntryFrames && room.epoch() == before; ++frame) {
        REQUIRE(room.placeOnPortal(exit.secret, true));
        room.step();
    }
    REQUIRE(room.epoch() != before);
    REQUIRE(room.hostMatch().context().transition == MatchTransition::SecretEnter);
    room.arrive(exit.secret);
    for (const auto& machine : room.machines) {
        REQUIRE(machine->play.scene()->challenge().state() == SecretChallenge::State::Collecting);
        REQUIRE(machine->play.scene()->challenge().totalCoins() > 0);
    }
}

void finishChallenge(NativeRoom& room, Finish finish, u64 latency) {
    if (finish == Finish::Coins) {
        collectEveryCoin(room);
        room.setLatency(latency);
        burnWonScroll(room);
    } else {
        room.setLatency(latency);
        outlastClock(room);
    }
    REQUIRE(room.hostMatch().context().transition == MatchTransition::SecretReturn);
    CHECK(room.hostMatch().context().challengeWon == (finish == Finish::Coins));
}

void playOn(NativeRoom& room, const SecretExit& exit) {
    const auto returned = room.epoch();
    const auto agreedBefore = room.hostMatch().nativeAgreement() != nullptr
                                  ? room.hostMatch().nativeAgreement()->agreedTick()
                                  : 0;
    for (u32 frame = 0; frame < kPlayOnFrames; ++frame) {
        room.stepMoving();
    }
    for (const auto& machine : room.machines) {
        INFO("machine detail " << machine->play.failureDetail());
        CHECK(machine->play.phase() == NativeOnlinePlay::Phase::Playing);
        CHECK(machine->session.match().context().epoch == returned);
        REQUIRE(machine->play.world());
        CHECK(machine->play.world()->ref().name == exit.parent);
    }
    REQUIRE(room.hostMatch().nativeAgreement() != nullptr);
    CHECK(room.hostMatch().nativeAgreement()->agreedTick() > agreedBefore + kPlayOnFrames / 2);
    CHECK(room.resyncFrames == 0);
    CHECK(room.dropSightings == 0);
}

void playSecretRoundTrip(NativeRoom& room, const SecretExit& exit, Finish finish, u64 latency = 0) {
    enterSecret(room, exit);
    finishChallenge(room, finish, latency);
    room.arrive(exit.parent);
    playOn(room, exit);
}

Vec3 bomberBeside(NativeRoom& room, const Vec3& icon) {
    const auto& layout = room.host().play.world()->layout();
    std::optional<Vec3> nearest;
    for (const auto& instance : layout.itemInstances()) {
        const auto& info = layout.itemInfos()[static_cast<usize>(instance.info)];
        if (info.type != ItemInfo::kPlacedEnemy ||
            Generators::paramOf(instance, 0) != kSuicideStrength ||
            static_cast<usize>(instance.minPlayers) > room.machines.size()) {
            continue;
        }
        if (!nearest || glm::distance(instance.position, icon) < glm::distance(*nearest, icon)) {
            nearest = instance.position;
        }
    }
    REQUIRE(nearest);
    return *nearest;
}

bool bomberRunning(const PlayScene& scene) {
    const auto& enemies = scene.enemies();
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        if (enemies.alive(id) && enemies.algorithmOf(id) == kSuicideWay &&
            enemies.animatorOf(id) != nullptr &&
            enemies.animatorOf(id)->action() == EnemyAction::Run) {
            return true;
        }
    }
    return false;
}

void wakeBomberBeside(NativeRoom& room, const SecretExit& exit) {
    const Vec3 icon = secretIcon(room, exit);
    const Vec3 bomber = bomberBeside(room, icon);
    room.synchronize();
    room.placeEveryone(glm::mix(icon, bomber, kBomberApproach));
    const auto running = [&room] {
        return std::ranges::all_of(room.machines, [](const auto& machine) {
            return bomberRunning(*machine->play.scene());
        });
    };
    for (u32 frame = 0; frame < kWakeFrames && !running(); ++frame) {
        room.step();
    }
    REQUIRE(running());
    for (u32 frame = 0; frame < kCryFrames; ++frame) {
        room.step();
    }
    room.synchronize();
}

}

TEST_CASE("the sky dominion's secret level returns every online peer to its parent and plays on",
          "[native-online-play][native-secret][secret-return][assets]") {
    const auto exit = skyExit();
    const auto machines = GENERATE(as<usize>{}, 1, 2, 3);
    const auto finish = GENERATE(Finish::Coins, Finish::Clock);
    const auto latency = GENERATE(as<u64>{}, 0, 4);
    CAPTURE(exit.parent, exit.secret, machines, static_cast<u32>(finish), latency);
    NativeRoom room({.machines = machines,
                     .initialLevel = exit.parent,
                     .soloCamera = true,
                     .inputDelay = static_cast<u8>(latency == 0 ? 1 : 3)});
    playSecretRoundTrip(room, exit, finish, latency);
}

TEST_CASE("a guest pressing through the secret return load leaves the room whole",
          "[native-online-play][native-secret][secret-return][assets]") {
    const auto exit = skyExit();
    const auto machines = GENERATE(as<usize>{}, 2, 3);
    CAPTURE(exit.parent, exit.secret, machines);
    NativeRoom room({.machines = machines, .initialLevel = exit.parent, .soloCamera = true});
    enterSecret(room, exit);
    collectEveryCoin(room);
    burnWonScroll(room);
    REQUIRE(room.hostMatch().context().transition == MatchTransition::SecretReturn);
    for (u32 frame = 0; frame < 3600 && !room.allPlaying(); ++frame) {
        std::vector<SessionInputs::Frame> frames(room.machines.size());
        auto& guest = frames.back()[NativeRoom::kDevice];
        guest.move = {{frame % 40 < 20 ? 1.0f : -1.0f, 0.0f}, 1.0f};
        guest.attack = frame % 3 == 0;
        guest.menu.select = frame % 7 == 0;
        guest.usePotion = frame % 11 == 0;
        room.step(frames);
    }
    room.arrive(exit.parent);
    playOn(room, exit);
}

TEST_CASE("a secret level entered after a resync rebuild returns and plays on",
          "[native-online-play][native-secret][secret-return][journal][assets]") {
    const auto exit = skyExit();
    const auto machines = GENERATE(as<usize>{}, 2, 3);
    CAPTURE(exit.parent, exit.secret, machines);
    NativeRoom room({.machines = machines, .initialLevel = exit.parent, .soloCamera = true});
    for (u32 frame = 0; frame < 40; ++frame) {
        room.stepMoving();
    }
    room.synchronize();
    ++NativeRoom::mutableActor(room.machines.back()->play, 0).save().gold;
    bool ordered = false;
    bool recovered = false;
    for (u32 frame = 0; frame < 900 && !recovered; ++frame) {
        room.step();
        ordered = ordered || room.hostMatch().resyncing();
        recovered = ordered && std::ranges::none_of(room.machines, [](const auto& machine) {
                        return machine->session.match().resyncing();
                    });
    }
    REQUIRE(ordered);
    REQUIRE(recovered);
    room.resyncFrames = 0;
    room.settle();
    room.synchronize();
    playSecretRoundTrip(room, exit, Finish::Coins);
}

TEST_CASE("a parent left while a bomber's cry sounds plays on after its secret level online",
          "[native-online-play][native-secret][secret-return][assets]") {
    const auto exit = exitFrom(kBomberParent);
    const auto machines = GENERATE(as<usize>{}, 1, 2, 3);
    const auto finish = GENERATE(Finish::Coins, Finish::Clock);
    CAPTURE(exit.parent, exit.secret, machines, static_cast<u32>(finish));
    NativeRoom room({.machines = machines, .initialLevel = exit.parent, .soloCamera = true});
    playSecretRoundTrip(room, exit, finish);
}

TEST_CASE("the sky dominion's spire plays on online after a bomber cried out as its secret "
          "level was taken",
          "[native-online-play][native-secret][secret-return][assets]") {
    const auto exit = skyExit();
    const auto machines = GENERATE(as<usize>{}, 1, 2, 3);
    CAPTURE(exit.parent, exit.secret, machines);
    NativeRoom room({.machines = machines, .initialLevel = exit.parent, .soloCamera = true});
    wakeBomberBeside(room, exit);
    REQUIRE(room.placeOnPortal(exit.secret, true));
    REQUIRE(room.host().play.scene()->opponents().recordedYells() > 0);
    playSecretRoundTrip(room, exit, Finish::Coins);
}

TEST_CASE("every realm's secret level returns two online peers to its parent and plays on",
          "[native-online-play][native-secret][secret-return][assets]") {
    for (const auto& exit : discoveredExits()) {
        DYNAMIC_SECTION(exit.parent << " to " << exit.secret) {
            NativeRoom room({.machines = 2, .initialLevel = exit.parent, .soloCamera = true});
            playSecretRoundTrip(room, exit, Finish::Coins);
        }
    }
}

TEST_CASE("a secret level lost on the clock saves each online machine's own players once",
          "[native-online-play][native-secret][secret-return][assets]") {
    const auto exit = skyExit();
    CAPTURE(exit.parent, exit.secret);
    NativeRoom room({.machines = 2, .initialLevel = exit.parent, .soloCamera = true});
    playSecretRoundTrip(room, exit, Finish::Clock);
    for (const auto& machine : room.machines) {
        CHECK_FALSE(machine->config.game.autoSave);
        CHECK(machine->store.autoSaves == 1);
    }
}

TEST_CASE("a slot handed out by a won secret level's online save stays on this machine's own "
          "copy and never reaches the shared party",
          "[native-online-play][native-secret][secret-return][assets]") {
    const auto exit = skyExit();
    CAPTURE(exit.parent, exit.secret);
    NativeRoom room({.machines = 2, .initialLevel = exit.parent, .soloCamera = true});
    for (usize index = 0; index < room.machines.size(); ++index) {
        room.machines[index]->store.hook = [index](std::span<PartyMember> members) {
            REQUIRE(members.size() == 1);
            members[0].slot = kHandedOutSlot + index;
        };
    }
    playSecretRoundTrip(room, exit, Finish::Coins);
    for (usize index = 0; index < room.machines.size(); ++index) {
        CAPTURE(index);
        auto& machine = *room.machines[index];
        CHECK(machine.store.autoSaves == 1);
        CHECK(machine.party.localMembers()[0].slot == kHandedOutSlot + index);
        for (const auto& member : machine.play.scene()->party()) {
            CHECK_FALSE(member.slot);
        }
    }
}

TEST_CASE("resync verifies each previous secret segment and repeats no challenge side effects",
          "[native-online-play][native-secret][journal][assets]") {
    NativeRoom room({.machines = 2, .initialLevel = "G1"});
    const auto go = [&](const std::string& name) {
        const u64 old = room.epoch();
        REQUIRE(room.hostMatch().requestConsole({0, "goto " + name}));
        for (u32 frame = 0; frame < kEntryFrames && room.epoch() == old; ++frame) {
            room.step();
        }
        REQUIRE(room.epoch() == old + 1);
        room.arrive(name);
    };
    for (usize segment = 0; segment < 2; ++segment) {
        REQUIRE(room.hostMatch().requestConsole({0, "get gold 50"}));
        for (u32 frame = 0; frame < 90; ++frame) {
            room.step();
        }
        go("S4");
        REQUIRE(room.hostMatch().context().transition == MatchTransition::SecretEnter);
        REQUIRE(room.hostMatch().requestConsole({0, "god"}));
        for (u32 frame = 0; frame < 30; ++frame) {
            room.step();
        }
        go("G1");
        REQUIRE(room.hostMatch().context().transition == MatchTransition::SecretReturn);
    }
    auto& guest = *room.machines.back();
    const auto* resumed = guest.play.scene();
    const auto saves = guest.store.autoSaves;
    const auto through = room.resyncFrames;
    ++NativeRoom::mutableActor(guest.play, 0).save().gold;
    for (u32 frame = 0; frame < 600; ++frame) {
        room.step();
        if (room.resyncFrames > through && !room.hostMatch().resyncing() &&
            !guest.session.match().resyncing()) {
            break;
        }
    }
    REQUIRE(room.resyncFrames > through);
    REQUIRE_FALSE(room.hostMatch().resyncing());
    REQUIRE_FALSE(guest.session.match().resyncing());
    room.synchronize();
    REQUIRE(guest.play.scene() != resumed);
    CHECK(guest.play.scene()->actor(0)->save().gold ==
          room.host().play.scene()->actor(0)->save().gold);
    CHECK_FALSE(guest.play.scene()->cheats(0).god);
    CHECK(guest.store.autoSaves == saves);
}
