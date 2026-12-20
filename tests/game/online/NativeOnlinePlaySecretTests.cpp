#include <algorithm>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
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
#include "game/players/ItemPickup.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::NativeRoom;

constexpr s32 kSkyRealm = 11;
constexpr std::string_view kTestRealm = "TEST";
constexpr std::string_view kBomberParent = "D3";
constexpr u32 kPlayOnFrames = 660;
constexpr u32 kEntryFrames = 1800;
constexpr u32 kScrollFrames = 1200;
constexpr u32 kClockMarginFrames = 900;
constexpr u32 kWakeFrames = 900;
constexpr u32 kCryFrames = 6;
constexpr f32 kBomberApproach = 0.5f;
constexpr usize kHandedOutSlot = 60;

struct SecretExit {
    std::string parent;
    s32 realm = -1;
    std::string secret;
};

enum class Finish : u8 { Coins, Clock };

std::vector<SecretExit> secretExits(const LevelCatalog& catalog,
                                    const std::filesystem::path& root) {
    std::vector<SecretExit> exits;
    for (const auto& realm : catalog.realms()) {
        if (realm.id < 0 || realm.id >= LevelRef::kSecretRealm || realm.file == kTestRealm) {
            continue;
        }
        for (const auto& name : realm.levels) {
            const auto level = catalog.byName(name);
            WorldLayout layout;
            if (!level || !layout.load(root / level->directory)) {
                continue;
            }
            for (const auto& contact : ExitPortals::contacts(layout, nullptr)) {
                if (!contact.secret) {
                    continue;
                }
                const auto& instance = layout.itemInstances()[static_cast<usize>(contact.instance)];
                const auto destination = catalog.byTag(ExitPortals::tagOf(instance));
                if (destination && destination->isSecret()) {
                    exits.push_back({name, realm.id, destination->name});
                }
            }
        }
    }
    return exits;
}

std::vector<SecretExit> discoveredExits() {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    auto exits = secretExits(catalog, root);
    REQUIRE_FALSE(exits.empty());
    return exits;
}

SecretExit skyExit() {
    const auto exits = discoveredExits();
    const auto sky = std::ranges::find(exits, kSkyRealm, &SecretExit::realm);
    REQUIRE(sky != exits.end());
    return *sky;
}

SecretExit exitFrom(std::string_view parent) {
    const auto exits = discoveredExits();
    const auto found = std::ranges::find(exits, parent, &SecretExit::parent);
    REQUIRE(found != exits.end());
    return *found;
}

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

void collectEveryCoin(NativeRoom& room) {
    const auto& items = room.host().play.scene()->world()->placedItems();
    for (usize index = 0; index < items.size(); ++index) {
        const auto& coin = items.item(index);
        if (coin.subtype != static_cast<s32>(ItemKind::Gold) || !coin.visible || coin.taken) {
            continue;
        }
        room.synchronize();
        room.placeEveryone(coin.position);
        room.step();
        room.step();
    }
    for (const auto& machine : room.machines) {
        REQUIRE(machine->play.scene()->challenge().won());
    }
}

void burnWonScroll(NativeRoom& room) {
    const auto before = room.epoch();
    for (u32 frame = 0; frame < kScrollFrames && room.epoch() == before; ++frame) {
        room.stepPressing(frame % 30 == 0);
    }
    REQUIRE(room.epoch() != before);
}

void outlastClock(NativeRoom& room) {
    const auto before = room.epoch();
    const f32 seconds = room.host().play.scene()->challenge().remaining();
    const auto limit = static_cast<u32>(seconds * 60.0f) + kClockMarginFrames;
    for (u32 frame = 0; frame < limit && room.epoch() == before; ++frame) {
        room.stepMoving();
    }
    REQUIRE(room.epoch() != before);
    for (const auto& machine : room.machines) {
        CHECK_FALSE(machine->play.scene()->challenge().won());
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

Vec3 secretIcon(NativeRoom& room, const SecretExit& exit) {
    const auto& portals = room.host().play.scene()->portals();
    std::optional<Vec3> icon;
    for (usize index = 0; index < portals.size() && !icon; ++index) {
        const auto& portal = portals.portal(index);
        if (portal.secret && portal.destination && portal.destination->name == exit.secret) {
            icon = portal.position;
        }
    }
    REQUIRE(icon);
    return *icon;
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
    const auto machines = GENERATE(as<usize>{}, 2, 3);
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
    const auto machines = GENERATE(as<usize>{}, 2, 3);
    const auto finish = GENERATE(Finish::Coins, Finish::Clock);
    CAPTURE(exit.parent, exit.secret, machines, static_cast<u32>(finish));
    NativeRoom room({.machines = machines, .initialLevel = exit.parent, .soloCamera = true});
    playSecretRoundTrip(room, exit, finish);
}

TEST_CASE("the sky dominion's spire plays on online after a bomber cried out as its secret "
          "level was taken",
          "[native-online-play][native-secret][secret-return][assets]") {
    const auto exit = skyExit();
    const auto machines = GENERATE(as<usize>{}, 2, 3);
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
