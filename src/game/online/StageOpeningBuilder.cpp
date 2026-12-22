#include "game/online/StageOpeningBuilder.h"

#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/characters/CharacterProfile.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/rollback/BitSet8.h"
#include "game/scenes/PlayScene.h"
#include "game/shop/ShopOrders.h"

namespace gdl::game {

StageOpeningBuilder::Opening StageOpeningBuilder::Opening::capture(
    const LevelRef& stage, std::span<const PartyMember> members, PlayOptions options,
    const std::array<ConsoleCheats, PlayOptions::kSeats>& cheats, f32 stopTimeTotal) {
    options.consoleCheats = cheats;
    Opening opening{stage, {members.begin(), members.end()}, std::move(options), stopTimeTotal};
    for (auto& member : opening.members) {
        const auto profile = CharacterProfile::capture(member.save);
        if (!profile) {
            log::error("Native online stage: invalid opening profile for seat {}", member.player);
            return {stage, {}, std::move(opening.options), stopTimeTotal};
        }
        member.save = profile->gameplayCopy();
    }
    return opening;
}

StageOpeningBuilder::Seating StageOpeningBuilder::Seating::of(std::span<const u8> seats) {
    SeatSet mask;
    s32 lowest = -1;
    for (const auto seat : seats) {
        if (seat < PlayOptions::kSeats) {
            mask.insert(seat);
            if (lowest < 0 || seat < lowest) {
                lowest = seat;
            }
        }
    }
    return {mask.bits(), lowest};
}

void StageOpeningBuilder::bind(RenderDevice& device, const GameServices& services,
                               const PlaySceneLinks& links) {
    m_device = &device;
    m_services = &services;
    m_links = links;
    m_towerCatalog.reset();
}

void StageOpeningBuilder::installExpansions(u8 installed) {
    m_expansions.configure(installed);
    m_links.gateways = installed != 0 ? &m_expansions : nullptr;
}

void StageOpeningBuilder::clear() {
    m_device = nullptr;
    m_services = nullptr;
    m_links = {};
    m_towerCatalog.reset();
}

bool StageOpeningBuilder::build(const Opening& opening, const Seating& seating, LevelWorld& world,
                                PlayScene& scene) {
    if (m_device == nullptr || m_services == nullptr || m_links.stopTimeTotal == nullptr) {
        return false;
    }
    *m_links.stopTimeTotal = opening.stopTimeTotal;
    if (opening.members.empty()) {
        return false;
    }
    auto options = opening.options;
    const bool loaded = opening.stage.realmId == -1
                            ? m_expansions.load(*m_device, m_services->unpackedRoot, opening.stage,
                                                opening.members, world, options, opening.arrival)
                            : world.load(*m_device, m_services->unpackedRoot, opening.stage);
    if (!loaded || !scene.open(*m_device, *m_services, world, opening.members, options, m_links)) {
        return false;
    }
    scene.setLocalSeats(seating.localSeats);
    scene.setSoloCameras(m_services->config != nullptr &&
                         m_services->config->multiplayer.soloCamera);
    scene.setFixedRoster(true);
    scene.setLiveHints(true);
    scene.setViewSeat(seating.viewSeat);
    return offerTowerShop(world, scene);
}

bool StageOpeningBuilder::offerTowerShop(const LevelWorld& world, PlayScene& scene) {
    if (!world.isTower() && !world.isImportedTower()) {
        return true;
    }
    if (!m_towerCatalog) {
        ShopCatalog catalog;
        const bool expanded =
            m_services->config != nullptr && m_services->config->game.expandedShop;
        if (!loadShopCatalog(catalog, m_services->unpackedRoot, expanded, m_services->strings)) {
            log::error("Native online stage: the tower's shop catalog could not be read");
            return false;
        }
        m_towerCatalog = std::move(catalog);
    }
    scene.setTowerShop(*m_towerCatalog);
    return true;
}

}
