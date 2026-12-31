#include "game/scenes/PaletteWarmAdapter.h"

#include <algorithm>
#include <exception>

#include "engine/assets/WorldData.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Log.h"

#include "game/addons/catalog/PaletteKindRow.h"
#include "game/enemies/MixedBroodFlyweight.h"
#include "game/level/SpawnedObjects.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"

namespace gdl::game {

PaletteWarmAdapter::PaletteWarmAdapter(const ConsoleStageFacade& stage, PlayConsoleFacade& console,
                                       PlayOpponentFacade opponents)
    : m_stage(stage), m_console(console), m_opponents(opponents) {}

bool PaletteWarmAdapter::names(const PaletteEntry& entry, const PackageManifest& manifest) {
    const Clock::time_point began = Clock::now();
    const bool named = namedThing(entry, manifest).has_value();
    m_spent += Clock::now() - began;
    return named;
}

WarmAnswer PaletteWarmAdapter::warm(const PaletteEntry& entry, const PackageManifest& manifest) {
    const Clock::time_point began = Clock::now();
    const std::optional<LentThing> lent = namedThing(entry, manifest);
    const WarmAnswer answer = lent.has_value() ? load(*lent) : WarmAnswer::NoName;
    m_spent += Clock::now() - began;
    return answer;
}

void PaletteWarmAdapter::logWarmed() const {
    log::info("Level {}: loaded ahead for add-ons: enemy kinds {}, great ones {}, objects {}, "
              "voice banks {}; {:.1f} ms",
              m_stage.level().name, m_kinds.size(), m_greatOnes.size(), m_objects.size(),
              m_banks.size(), std::chrono::duration<f64, std::milli>(m_spent).count());
}

std::optional<PaletteWarmAdapter::LentThing>
PaletteWarmAdapter::namedThing(const PaletteEntry& entry, const PackageManifest& manifest) {
    std::optional<PaletteThing> thing = PaletteRegistryFlyweight::thingOf(entry, manifest);
    if (!thing.has_value()) {
        return std::nullopt;
    }
    LentThing lent{.thing = *std::move(thing), .lender = std::nullopt};
    if (lent.thing.lender.has_value()) {
        lent.lender = m_stage.levelNamed(*lent.thing.lender);
        if (!lent.lender.has_value()) {
            return std::nullopt;
        }
    }
    return isThere(lent) ? std::optional{std::move(lent)} : std::nullopt;
}

bool PaletteWarmAdapter::isThere(const LentThing& lent) {
    switch (lent.thing.kind) {
    case GamePaletteKind::Enemy:
    case GamePaletteKind::GreatOne: return true;
    case GamePaletteKind::Item: return m_console.hasItemRecord(lent.thing.name);
    case GamePaletteKind::Generator: return !lent.thing.brood || !broodOf(lent).empty();
    case GamePaletteKind::Object: break;
    }
    if (!lent.lender.has_value()) {
        return false;
    }
    const WorldLayout* const layout = m_console.borrowLayout(*lent.lender);
    return layout == nullptr || SpawnedObjects::objectNamed(*layout, lent.thing.name).has_value();
}

std::span<const s32> PaletteWarmAdapter::broodOf(const LentThing& lent) const {
    return MixedBroodFlyweight::broodKinds(lent.lender.has_value() ? lent.lender->realmId
                                                                   : m_stage.level().realmId);
}

WarmAnswer PaletteWarmAdapter::load(const LentThing& lent) {
    const auto answerOf = [](bool loaded) {
        return loaded ? WarmAnswer::Ready : WarmAnswer::LoadFailed;
    };
    try {
        switch (lent.thing.kind) {
        case GamePaletteKind::Enemy: {
            const bool loaded = loadKinds({&lent.thing.enemyKind, 1});
            if (loaded) {
                loadVoices(lent.lender);
            }
            return answerOf(loaded);
        }
        case GamePaletteKind::Item: return WarmAnswer::Ready;
        case GamePaletteKind::Generator: return answerOf(loadGenerator(lent));
        case GamePaletteKind::GreatOne: return answerOf(loadGreatOne(lent));
        case GamePaletteKind::Object: return loadObject(lent);
        }
    } catch (const std::exception& damage) {
        log::warn("{} could not be loaded ahead for an add-on: {}", lent.thing.name, damage.what());
    }
    return WarmAnswer::LoadFailed;
}

bool PaletteWarmAdapter::loadKinds(std::span<const s32> kinds) {
    return std::ranges::all_of(kinds, [this](s32 kind) {
        const bool loaded = m_opponents.warmKind(kind);
        if (loaded) {
            m_kinds.insert(kind);
        }
        return loaded;
    });
}

bool PaletteWarmAdapter::loadGenerator(const LentThing& lent) {
    if (!loadKinds(lent.thing.brood ? broodOf(lent)
                                    : std::span<const s32>{&lent.thing.enemyKind, 1})) {
        return false;
    }
    if (lent.thing.brood && lent.lender.has_value()) {
        if (m_console.borrowItems(*lent.lender) == nullptr) {
            return false;
        }
        m_console.borrowLayout(*lent.lender);
    }
    loadVoices(lent.lender);
    return true;
}

bool PaletteWarmAdapter::loadGreatOne(const LentThing& lent) {
    const char realm =
        lent.lender.has_value() && !lent.lender->name.empty() ? lent.lender->name.front() : '\0';
    if (!m_opponents.warmGreatOne(lent.thing.greatOne, lent.thing.form, realm)) {
        return false;
    }
    m_greatOnes.emplace(lent.thing.name, realm);
    return true;
}

WarmAnswer PaletteWarmAdapter::loadObject(const LentThing& lent) {
    if (!lent.lender.has_value()) {
        return WarmAnswer::NoName;
    }
    switch (m_console.warmObject(*lent.lender, lent.thing.name)) {
    case SpawnedObjects::WarmOutcome::Ready:
        m_objects.emplace(lent.lender->name, lent.thing.name);
        return WarmAnswer::Ready;
    case SpawnedObjects::WarmOutcome::NoName: return WarmAnswer::NoName;
    case SpawnedObjects::WarmOutcome::LoadFailed: break;
    }
    return WarmAnswer::LoadFailed;
}

void PaletteWarmAdapter::loadVoices(const std::optional<LevelRef>& lender) {
    if (!lender.has_value()) {
        return;
    }
    const WorldData* const data = m_console.borrowData(*lender);
    const LevelInfo* const level = data != nullptr ? data->level(lender->name) : nullptr;
    const LevelAudioInfo* const audio = level != nullptr ? data->audio(level->audioIndex) : nullptr;
    if (m_console.warmOpponentSounds(audio)) {
        m_banks.insert(audio->bank);
    }
}

} // namespace gdl::game
