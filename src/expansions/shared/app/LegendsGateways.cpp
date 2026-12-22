#include "expansions/shared/app/LegendsGateways.h"

#include <array>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"

#include "expansions/dreamcast/formats/LegendsDreamcastScene.h"
#include "expansions/shared/app/LegendsSoundtracks.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "expansions/shared/scenes/LegendsFiles.h"
#include "expansions/shared/scenes/LegendsMapCatalog.h"
#include "game/online/ExpansionStages.h"

namespace gdl::game {
namespace {

/** A campaign's tower, as Sumner's gateway leads to it. */
struct LegendsGateway {
    LegendsPlatform platform;
    std::string_view label; ///< the text id of its name among Sumner's choices
    std::string_view tower; ///< its folder among the campaign's maps
};

/** The N64's stage table names its tower tower2; the Dreamcast's worlddata/tower.wad holds the
 * one level T1, extracted as levelt1 (legendsTowerPath). */
constexpr std::array kGateways{
    LegendsGateway{LegendsPlatform::N64, "legends.n64.gateway.label", "tower2"},
    LegendsGateway{LegendsPlatform::Dreamcast, "legends.dreamcast.gateway.label", "levelt1"}};

bool completeCampaign(LegendsPlatform platform, std::span<const LegendsMapEntry> maps,
                      const AssetLocator& root) {
    const bool n64 = platform == LegendsPlatform::N64;
    if (n64) {
        for (const auto* const file :
             {"_program/Boss.bin", "audio/mort.mdir", "strlib.wad", "english/advisor.wad",
              "english/permadvice.wad", "english/scroll_mtn.wad", "english/scroll_town.wad",
              "english/scroll_castle.wad", "english/scroll_battle.wad", "english/scroll_ice.wad",
              "Font/glfm3.fnt", "Font/bigfont.fnt", "hud/objects.wad"}) {
            if (!nonemptyFile(root, file)) {
                return false;
            }
        }
        for (const auto* const table : {"ppow", "pdec", "pgen", "ptrap", "ptel", "pcon", "prnd"}) {
            if (!nonemptyFile(root, std::string{"items/generic/"} + table + ".rom")) {
                return false;
            }
        }
    } else {
        const AssetLocator audio{root.root().parent_path() / "disc/AUDIO"};
        if (!nonemptyFile(audio, "aud_data.rom") || !nonemptyFile(audio, "announce.bnk")) {
            return false;
        }
        for (const auto* const file :
             {"generators/objects.rom", "powerups/objects.rom", "weapons/objects.rom",
              "fonts/8hi_fonts5.fnt", "fonts/font32.fnt", "static/objects.rom",
              "static/textures.rom"}) {
            if (!nonemptyFile(root, file)) {
                return false;
            }
        }
    }
    const auto stages = ExpansionStages::maps(platform);
    for (const auto name : stages) {
        const auto path = legendsMapPath(maps, name);
        if (!path) {
            return false;
        }
        const AssetLocator files{*path};
        if (n64) {
            if (!nonemptyFile(files, "ipr.rom") || !nonemptyFile(files, "ist.rom")) {
                return false;
            }
        } else if (!nonemptyFile(files, "textures.rom") || !nonemptyFile(files, "anim.rom") ||
                   !nonemptyFile(root, formats::dreamcastLegendsWorldDataFile(name)) ||
                   !nonemptyFile(root, "items/" + std::string{name.substr(0, name.size() - 1)} +
                                           "/objects.rom")) {
            return false;
        }
    }
    return !stages.empty();
}

/** The folder of the campaign's tower, when its extraction holds the tower whole. */
std::optional<std::filesystem::path> usableTower(const LegendsGateway& gateway,
                                                 const std::filesystem::path& assetRoot,
                                                 const std::filesystem::path& executableDirectory,
                                                 const std::filesystem::path& workingDirectory,
                                                 bool online = false) {
    const auto maps =
        legendsMaps(gateway.platform, assetRoot, executableDirectory, workingDirectory);
    auto tower = legendsMapPath(maps, gateway.tower);
    if (!tower) {
        return std::nullopt;
    }
    const AssetLocator root{tower->parent_path().parent_path()};
    if (online && !completeCampaign(gateway.platform, maps, root)) {
        return std::nullopt;
    }
    if (gateway.platform == LegendsPlatform::Dreamcast) {
        // The scene adapter will not open a Dreamcast map without its textures.
        return nonemptyFile(AssetLocator{*tower}, "textures.rom") ? tower : std::nullopt;
    }
    // Without the program tables the N64 tower opens as a plain map, with no gates, ceremonies
    // or Sumner (LegendsSceneAdapter::loadN64 and LegendsLevel's Sumner).
    return nonemptyFile(root, "_program/game.bin") && nonemptyFile(root, "_program/Tower.bin")
               ? tower
               : std::nullopt;
}

} // namespace

std::vector<GatewayWorld> legendsGatewayWorlds(const std::filesystem::path& assetRoot,
                                               const std::filesystem::path& executableDirectory,
                                               const std::filesystem::path& workingDirectory,
                                               bool online) {
    std::vector<GatewayWorld> worlds;
    worlds.reserve(kGateways.size());
    for (const LegendsGateway& gateway : kGateways) {
        bool usable = false;
        try {
            usable = usableTower(gateway, assetRoot, executableDirectory, workingDirectory, online)
                         .has_value();
        } catch (const std::exception& error) {
            log::warn("Legends gateway to {}: {}", gateway.tower, error.what());
        }
        const auto label =
            online ? (gateway.platform == LegendsPlatform::N64 ? kLegendsN64SoundtrackLabel
                                                               : kLegendsDreamcastSoundtrackLabel)
                   : gateway.label;
        worlds.push_back({static_cast<u8>(gateway.platform), std::string(label), usable});
    }
    return worlds;
}

std::optional<LegendsGatewayTower>
legendsGatewayTower(u8 world, const std::filesystem::path& assetRoot,
                    const std::filesystem::path& executableDirectory,
                    const std::filesystem::path& workingDirectory) {
    for (const LegendsGateway& gateway : kGateways) {
        if (static_cast<u8>(gateway.platform) != world) {
            continue;
        }
        try {
            if (auto tower =
                    usableTower(gateway, assetRoot, executableDirectory, workingDirectory)) {
                return LegendsGatewayTower{gateway.platform, std::move(*tower)};
            }
        } catch (const std::exception& error) {
            log::warn("Legends gateway to {}: {}", gateway.tower, error.what());
        }
    }
    return std::nullopt;
}

} // namespace gdl::game
