#include <algorithm>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"
#include "game/level/Chests.h"
#include "game/players/PowerupEffects.h"

namespace gdl::game {

std::optional<usize> LegendsSceneAdapter::placeXraySource(RenderDevice& device,
                                                          std::string_view name,
                                                          const Vec3& position) {
    const usize index = m_fixtures.size();
    ItemInstance placement;
    placement.position = position;
    place(device, name, placement);
    if (m_fixtures.size() == index) {
        return std::nullopt;
    }
    m_hiddenFixtures[index] = true;
    return index;
}

void LegendsSceneAdapter::bindXray(usize index) {
    auto& container = m_containers[index];
    const auto source = std::ranges::find_if(
        container.outcomes, [](const auto& outcome) { return outcome.xray.has_value(); });
    if (container.state.definition().kind != LegendsContainerDefinition::Kind::Chest ||
        source == container.outcomes.end()) {
        return;
    }
    ItemFigure preview = m_fixtures[*source->xray];
    preview.placeAt(
        glm::scale(m_fixtures[container.closedFigure].transform(), Vec3{Chests::kPreviewScale}));
    container.xrayFigure = m_fixtures.size();
    m_fixtures.push_back(std::move(preview));
    m_hiddenFixtures.push_back(true);
    m_heldFixtures.push_back(false);
    m_fixtureOpacity.push_back(1);
}

std::optional<usize> LegendsSceneAdapter::upcomingOutcome(usize index) const {
    const auto& container = m_containers[index];
    std::optional<u16> key;
    if (container.selector) {
        if (const auto choice = m_lootSelectors.upcoming(*container.selector)) {
            key = choice->resolvedTemplateKey;
        }
    } else if (container.dreamcastContents) {
        if (const auto row = m_dreamcastLoot.upcoming(*container.dreamcastContents,
                                                      container.state.definition().nativeIndex)) {
            key = static_cast<u16>(*row);
        }
    } else if (!container.outcomes.empty()) {
        return 0;
    }
    if (!key) {
        return std::nullopt;
    }
    const auto found =
        std::ranges::find(container.outcomes, *key, &ContainerPresentation::Outcome::key);
    if (found == container.outcomes.end()) {
        return std::nullopt;
    }
    return static_cast<usize>(found - container.outcomes.begin());
}

void LegendsSceneAdapter::concealXray(usize index) {
    auto& container = m_containers[index];
    if (!container.xrayShown) {
        return;
    }
    container.xrayShown.reset();
    m_hiddenFixtures[*container.xrayFigure] = true;
    m_fixtureOpacity[container.closedFigure] = 1;
}

usize LegendsSceneAdapter::seeThrough(std::span<const ChestVisitor> party) {
    std::vector<std::optional<Vec3>> shut(m_containers.size());
    std::vector<usize> upcoming(m_containers.size(), 0);
    const bool looking = std::ranges::any_of(party, &ChestVisitor::xray);
    for (usize i = 0; looking && i < m_containers.size(); ++i) {
        const auto& container = m_containers[i];
        if (!container.xrayFigure || container.state.state() != LegendsContainer::State::Closed ||
            !container.state.definition().interactive || !fixtureVisible(container.closedFigure)) {
            continue;
        }
        const auto outcome = upcomingOutcome(i);
        if (outcome && container.outcomes[*outcome].xray) {
            shut[i] = m_fixtures[container.closedFigure].position();
            upcoming[i] = *outcome;
        }
    }
    const std::vector<bool> seen = Chests::xraySight(shut, party);
    usize fresh = 0;
    for (usize i = 0; i < m_containers.size(); ++i) {
        if (!seen[i]) {
            concealXray(i);
            continue;
        }
        auto& container = m_containers[i];
        const auto& outcome = container.outcomes[upcoming[i]];
        auto& preview = m_fixtures[*container.xrayFigure];
        fresh += container.xrayShown ? 0U : 1U;
        const bool changed = container.xrayShown != outcome.key;
        if (changed) {
            container.xrayShown = outcome.key;
            preview = m_fixtures[*outcome.xray];
            const auto* animation = preview.sequenceInfo(0);
            preview.play(0, animation != nullptr && animation->repeats
                                ? ItemFigure::Playback::Loop
                                : ItemFigure::Playback::Once);
        }
        preview.placeAt(glm::scale(m_fixtures[container.closedFigure].transform(),
                                   Vec3{Chests::kPreviewScale}));
        if (changed) {
            preview.capturePresentation();
        }
        m_hiddenFixtures[*container.xrayFigure] = false;
        m_fixtureOpacity[container.closedFigure] = Chests::kXrayShellAlpha;
    }
    return fresh;
}

void LegendsLevel::seeIntoChests(std::span<PlayerActor* const> players) {
    std::vector<ChestVisitor> party;
    party.reserve(players.size());
    for (const PlayerActor* actor : players) {
        if (actor != nullptr) {
            const auto& inventory = actor->save().progress().inventory;
            party.push_back({.position = actor->position(),
                             .radius = actor->reach(),
                             .keys = inventory.keys,
                             .xray = PowerupEffects::of(inventory).xray()});
        }
    }
    m_xrayReveals += m_world.adapter()->seeThrough(party);
}

bool LegendsLevel::playXrayCue() {
    if (platform() != LegendsPlatform::Dreamcast) {
        return false;
    }
    m_opponentSounds.push_back(kDreamcastXraySound);
    return true;
}

} // namespace gdl::game
