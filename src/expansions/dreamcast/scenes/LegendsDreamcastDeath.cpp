#include <format>
#include <optional>
#include <string>
#include <utility>

#include "engine/core/Error.h"

#include "expansions/dreamcast/assets/LegendsDreamcastArchive.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace gdl::game {

std::optional<usize>
LegendsSceneAdapter::bindDreamcastDeath(RenderDevice& device,
                                        const std::filesystem::path& nativeRoot, u32 nativeIndex,
                                        const Vec3& position) {
    if (!m_dreamcastDeathArchiveTried) {
        m_dreamcastDeathArchiveTried = true;
        try {
            if (auto archive = loadLegendsDreamcastArchive(nativeRoot / "monsters/death")) {
                m_dreamcastDeathArchive = archive.get();
                m_archives.push_back(std::move(archive));
            }
        } catch (const FormatError& error) {
            m_warnings.push_back(
                std::format("Dreamcast Death library is invalid: {}", error.what()));
        } catch (const FileError& error) {
            m_warnings.push_back(
                std::format("Dreamcast Death library could not be read: {}", error.what()));
        }
    }
    if (m_dreamcastDeathArchive == nullptr) {
        return {};
    }
    if (m_deaths.size() >= LegendsDeath::kMost) {
        throw FormatError("Too many native Death statues");
    }
    ItemInstance placement;
    placement.position = position;
    const usize figure = m_fixtures.size();
    place(device, "DEATH_STATUE", placement, 1, 0, m_dreamcastDeathArchive);
    if (figure == m_fixtures.size()) {
        return {};
    }
    m_hiddenFixtures[figure] = true;
    m_deaths.push_back({LegendsDeath::contained(nativeIndex, position), figure,
                        m_fixtures[figure].transform(), -1, false});
    return m_deaths.size() - 1;
}

} // namespace gdl::game
