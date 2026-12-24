#include "game/level/LFNativeStage.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/assets/WorldData.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"
#include "engine/io/File.h"

#include "game/level/ExitPortals.h"
#include "game/level/ItemFigure.h"
#include "game/level/LFCampaign.h"
#include "game/level/LFStockSnapshot.h"

namespace gdl::game {
namespace {
bool sameTablePrefix(std::span<const u8> original, std::span<const u8> edited, usize field,
                     usize stride) {
    const usize count = readU32LE(original, field);
    const usize from = readU32LE(original, field + 4);
    const usize to = readU32LE(edited, field + 4);
    if (count > readU32LE(edited, field) || from > original.size() || to > edited.size() ||
        count > (original.size() - from) / stride || count > (edited.size() - to) / stride) {
        return false;
    }
    return std::ranges::equal(original.subspan(from, count * stride),
                              edited.subspan(to, count * stride));
}

bool sameNativeItems(const LFStage& stage, const LFStockSnapshot& stock, usize& originalCount) {
    // The stock routes are pinned at the paired checkpoint. The Tower can append
    // exits. No original controller, exit or locator can be repurposed by a binding.
    const auto original = readFile(stock.path(stage.stockScene() + 3));
    const auto edited = readFile(stage.root / "scene/worlds.ps2");
    if (original.size() < 96 || edited.size() < 96) {
        return false;
    }
    originalCount = readU32LE(original, 80);
    return sameTablePrefix(original, edited, 72, 80) &&
           sameTablePrefix(original, edited, 80, 60) &&
           sameTablePrefix(original, edited, 88, 28);
}

bool ordinaryExit(const WorldLayout& layout, const ItemInstance& instance) {
    if (instance.info < 0 || static_cast<usize>(instance.info) >= layout.itemInfos().size()) {
        return false;
    }
    const auto& info = layout.itemInfos()[static_cast<usize>(instance.info)];
    return info.type == ExitPortals::kExitItem && info.subtype == 0 &&
           instance.params[4] == 0 && instance.params[5] == 0 &&
           std::isfinite(info.radius) && info.radius > 0 &&
           std::isfinite(instance.position.x) && std::isfinite(instance.position.y) &&
           std::isfinite(instance.position.z);
}
}

std::optional<std::string> checkLFStage(LFStage& stage, const LFStockSnapshot& stock,
                                        bool& gameplay) {
    const auto wad = stage.root / "stage.wad";
    WorldData descriptor;
    if (!descriptor.load(wad) || stage.worldIndex >= descriptor.levels().size()) {
        return "missing WAD level";
    }
    const auto& level = descriptor.levels()[stage.worldIndex];
    if ((!stage.native || stage.authoredScene()) &&
        (level.bossType >= 0 || (level.flags & LevelInfo::kTimed) != 0)) {
        return "unsupported stage role";
    }
    stage.nativeReturn = !stage.stockRoutes || level.bossType >= 0 || stage.ref.isSecret() ||
                         ((level.flags & LevelInfo::kTimed) != 0u);
    usize originalCount = stage.stockRoutes ? 0 : stage.originalItems;
    if (stage.authoredScene()) {
        if (level.rune != 0 || level.legend != 0 || stage.exits.empty()) {
            return "unexpected stock reward or missing exit";
        }
    } else if (stage.native) {
        // The child has checked every original role, tagged exit and controller.
        if (!stage.ref.isTower() && !stage.exits.empty() &&
            (level.bossType >= 0 || ((level.flags & LevelInfo::kTimed) != 0u))) {
            return "a boss or timed stage cannot add a departure";
        }
        if (level.name != stage.ref.name) {
            return "stock role does not match level descriptor";
        }
    } else {
        const auto& original = stock.path(stage.ref.isTower() ? 2476 : 2477);
        if (level.name != stage.ref.name ||
            !std::filesystem::equivalent(wad, original)) {
            return "changed stock level descriptor";
        }
        if (!sameNativeItems(stage, stock, originalCount)) {
            return "changed native items or markers";
        }
    }
    WorldLayout layout;
    if (!layout.load(stage.root / "scene") || (layout.findLocator(LocatorKind::Start) == nullptr) ||
        (layout.findLocator(LocatorKind::CameraStart) == nullptr)) {
        return "missing world, Start0 or CameraStart0";
    }
    const auto& items = layout.itemInstances();
    usize bound = 0;
    // Different native exits may cover different party sizes. A minimum of
    // two and a solo-only exit together are a valid return for everybody.
    std::bitset<4> returns;
    // An exported logical marker has no collision index and twelve zero
    // parameter bytes. Some original native exits also have empty tags.
    const auto bytes = stage.stockRoutes ? readFile(stage.root / "scene" / "worlds.ps2")
                                         : std::vector<u8>{};
    const auto marker = [&](usize id) {
        // I1 contains a zero-parameter return with a native collision pointer.
        const usize row = readU32LE(bytes, 84) + id * 60;
        return readU16LE(bytes, row + 4) == 0xffff &&
               std::ranges::all_of(items[id].params, [](u8 value) { return value == 0; });
    };
    for (usize i = originalCount; i < items.size(); ++i) {
        if (stage.exit(static_cast<s32>(i))) {
            if (!ordinaryExit(layout, items[i]) || (stage.stockRoutes && !marker(i))) {
                return "binding does not name an ordinary exit";
            }
            ++bound;
        } else if (stage.native && !stage.authoredScene()) {
            const auto& instance = items[i];
            if (instance.info >= 0 && static_cast<usize>(instance.info) < layout.itemInfos().size()) {
                const auto& info = layout.itemInfos()[static_cast<usize>(instance.info)];
                if (info.type == ExitPortals::kExitItem && info.subtype == 0) {
                    if (stage.stockRoutes ? marker(i) :
                        instance.params[4] == 0 && instance.params[5] == 0) {
                        return "unbound native exit";
                    }
                    for (usize n = 0; n < returns.size(); ++n) {
                        if (shownToParty(instance.minPlayers, static_cast<s32>(n + 1))) {
                            returns.set(n);
                        }
                    }
                }
            }
        } else if (stage.authoredScene() && !ordinaryExit(layout, items[i])) {
            // The isolated decoder admits only verified gameplay records here.
            gameplay = true;
        } else {
            return "unbound or unsupported native exit";
        }
    }
    stage.nativeReturn |= returns.all();
    if (bound != stage.exits.size()) {
        return "missing authored exit";
    }
    return std::nullopt;
}

}
