#pragma once

#include <chrono>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>

#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

#include "game/addons/play/PaletteWarmStrategy.h"
#include "game/addons/stage/PaletteRegistryFlyweight.h"
#include "game/level/LevelCatalog.h"
#include "game/scenes/play/PlayOpponentFacade.h"

namespace gdl::game {

class ConsoleStageFacade;
class PlayConsoleFacade;

class PaletteWarmAdapter final : public PaletteWarmStrategy {
public:
    PaletteWarmAdapter(const ConsoleStageFacade& stage, PlayConsoleFacade& console,
                       PlayOpponentFacade opponents);

    bool names(const PaletteEntry& entry, const PackageManifest& manifest) override;
    WarmAnswer warm(const PaletteEntry& entry, const PackageManifest& manifest) override;

    void logWarmed() const;

private:
    using Clock = std::chrono::steady_clock;

    struct LentThing {
        PaletteThing thing;
        std::optional<LevelRef> lender;
    };

    std::optional<LentThing> namedThing(const PaletteEntry& entry, const PackageManifest& manifest);
    bool isThere(const LentThing& lent);
    std::span<const s32> broodOf(const LentThing& lent) const;

    WarmAnswer load(const LentThing& lent);
    bool loadKinds(std::span<const s32> kinds);
    bool loadGenerator(const LentThing& lent);
    bool loadGreatOne(const LentThing& lent);
    WarmAnswer loadObject(const LentThing& lent);
    void loadVoices(const std::optional<LevelRef>& lender);

    const ConsoleStageFacade& m_stage;
    PlayConsoleFacade& m_console;
    PlayOpponentFacade m_opponents;

    std::set<s32> m_kinds;
    std::set<std::pair<std::string, char>> m_greatOnes;
    std::set<std::pair<std::string, std::string>> m_objects;
    std::set<std::string> m_banks;
    Clock::duration m_spent{};
};

} // namespace gdl::game
