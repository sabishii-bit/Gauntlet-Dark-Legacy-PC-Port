#pragma once
#include <algorithm>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/level/ExitPortals.h"
#include "game/level/LevelCatalog.h"
#include "game/level/SecretChallenge.h"
#include "game/online/NativeRoom.h"
#include "game/players/ItemPickup.h"

namespace gdl::test::secret {
using namespace game;
inline constexpr s32 kSkyRealm = 11;
inline constexpr std::string_view kTestRealm = "TEST";
inline constexpr u32 kScrollFrames = 1200;
inline constexpr u32 kClockMarginFrames = 900;

struct SecretExit {
    std::string parent;
    s32 realm = -1;
    std::string secret;
};

inline std::vector<SecretExit> secretExits(const LevelCatalog& catalog,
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

inline std::vector<SecretExit> discoveredExits() {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    auto exits = secretExits(catalog, root);
    REQUIRE_FALSE(exits.empty());
    return exits;
}

inline SecretExit skyExit() {
    const auto exits = discoveredExits();
    const auto sky = std::ranges::find(exits, kSkyRealm, &SecretExit::realm);
    REQUIRE(sky != exits.end());
    return *sky;
}

inline SecretExit exitFrom(std::string_view parent) {
    const auto exits = discoveredExits();
    const auto found = std::ranges::find(exits, parent, &SecretExit::parent);
    REQUIRE(found != exits.end());
    return *found;
}

inline void collectEveryCoin(NativeRoom& room) {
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

inline void burnWonScroll(NativeRoom& room) {
    const auto before = room.epoch();
    for (u32 frame = 0; frame < kScrollFrames && room.epoch() == before; ++frame) {
        room.stepPressing(frame % 30 == 0);
    }
    REQUIRE(room.epoch() != before);
}

inline void outlastClock(NativeRoom& room) {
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

inline Vec3 secretIcon(NativeRoom& room, const SecretExit& exit) {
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

}
