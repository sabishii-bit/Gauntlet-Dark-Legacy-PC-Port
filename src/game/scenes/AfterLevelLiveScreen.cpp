#include <array>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/scenes/AfterLevelScene.h"

namespace gdl::game {
namespace {
constexpr std::array<s32, 3> kTowerTallyMaxima{1000, 100, 1000};
} // namespace
bool AfterLevelScene::openLive(RenderDevice& device, const GameServices& services,
                               std::span<const PartyMember> local, ShopCatalog catalog,
                               std::string_view levelName) {
    close();
    m_bossLevel = false;
    m_services = &services;
    m_device = &device;
    m_time = 0;
    m_frameTime = 0;
    m_elapsed = 0;
    try {
        if (catalog.items().empty() || !loadBanks(services, m_classes)) {
            close();
            return false;
        }
        m_liveCatalog = std::move(catalog);
        predecode(m_liveCatalog, local);
        m_boxes.preloadStatus();
        m_liveLevelName = levelName;
        m_liveMembers.assign(local.begin(), local.end());
        m_lookTried = services.config != nullptr ? services.config->display.shopStyle : "";
        openLook(liveSetup());
        m_open = true;
        m_live = true;
    } catch (const std::exception& e) {
        log::warn("Online shop screen: {}", e.what());
        close();
        return false;
    }
    try {
        loadCommon();
    } catch (const std::exception& e) {
        log::warn("Shop sound sources: {}", e.what());
    }
    if (services.sounds != nullptr) {
        loadMusicBank(m_liveLevelName);
    }
    return true;
}
bool AfterLevelScene::beginVisit(std::span<const PartyMember> members,
                                 const std::array<s32, 4>& inputSlots) {
    if (!m_live) {
        return false;
    }
    endVisit();
    try {
        m_session.start(members, {}, kTowerTallyMaxima, m_classes, ShopCatalog{m_liveCatalog},
                        ShopVisit::Shop);
    } catch (const std::exception& e) {
        log::warn("Online shop visit: {}", e.what());
        return false;
    }
    resetScroll();
    m_time = 0;
    m_frameTime = 0;
    m_pointerTargets.clear();
    m_hoverTargets.fill(std::nullopt);
    m_lastPointer.fill(std::nullopt);
    m_lookEvents.clear();
    m_liveTrades.clear();
    m_inputSlots = inputSlots;
    m_tradesHeld.fill(false);
    if (m_look != nullptr) {
        m_look->beginVisit();
    }
    m_visiting = true;
    startMusic();
    return true;
}
void AfterLevelScene::followLive(s32 seat, const CharacterSave& save) {
    if (m_visiting) {
        m_session.follow(seat, save);
    }
}
void AfterLevelScene::holdTrades(s32 seat, bool held) {
    m_tradesHeld.at(static_cast<usize>(seat)) = held;
}
std::vector<LiveShopTrade> AfterLevelScene::takeLiveTrades() {
    return std::exchange(m_liveTrades, {});
}
void AfterLevelScene::noteLiveTrades() {
    for (const ShopLane& lane : m_session.lanes()) {
        if (!lane.transacted ||
            (lane.feedback != ShopResult::Bought && lane.feedback != ShopResult::Sold)) {
            continue;
        }
        const auto kind =
            lane.feedback == ShopResult::Bought ? ShopOrder::Kind::Buy : ShopOrder::Kind::Sell;
        m_liveTrades.push_back({.seat = lane.member.player,
                                .order = {.kind = kind, .row = static_cast<u8>(lane.flashRow)}});
    }
}
void AfterLevelScene::endVisit() {
    if (!m_visiting) {
        return;
    }
    m_visiting = false;
    stopScreenSounds();
    if (m_lookSounds != nullptr && m_services->sounds != nullptr) {
        try {
            m_lookSounds->endVisit(*m_services->sounds);
        } catch (const std::exception& error) {
            log::warn("Results and shop look sounds: {}", error.what());
        }
    }
    m_effects.clear();
    m_announcement = Effect{};
    m_lastSounds.clear();
    m_lookEvents.clear();
}
void AfterLevelScene::settleLook() {
    if (!m_live || m_visiting || m_services->config == nullptr) {
        return;
    }
    const std::string& chosen = m_services->config->display.shopStyle;
    if (chosen == m_lookTried) {
        return;
    }
    m_lookTried = chosen;
    releaseLook();
    releaseLookSounds();
    openLook(liveSetup());
}
ShopSoundsSetup AfterLevelScene::liveSetup() const {
    return {.visit = ShopVisit::Shop,
            .levelName = m_liveLevelName,
            .bossLevel = false,
            .party = m_liveMembers,
            .worldGame = {}};
}
} // namespace gdl::game
