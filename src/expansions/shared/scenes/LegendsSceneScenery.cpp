#include "engine/core/Types.h"

#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace gdl::game {

bool LegendsSceneAdapter::worldObjectVisible(usize object) const {
    if ((m_dreamcastTower && !m_dreamcastTower->visible(object)) ||
        !m_worldMovement.visible(object) || !m_scenery.visible(object)) {
        return false;
    }
    return m_bossEruption.visible(object).value_or(object >= m_hiddenWorldObjects.size() ||
                                                   !m_hiddenWorldObjects[object]);
}

bool LegendsSceneAdapter::strikeScenery(s32 localId, f32 power, u32 flags) {
    return m_platform == LegendsPlatform::Dreamcast ? strikeDreamcastScenery(localId, power, flags)
                                                    : strikeN64Scenery(localId, power, flags);
}

bool LegendsSceneAdapter::strikeWorldObject(s32 object, f32 power, u32 flags) {
    if (object < 0) {
        return false;
    }
    return m_platform == LegendsPlatform::Dreamcast
               ? strikeDreamcastWorldObject(object, power, flags)
               : strikeN64WorldObject(object, power, flags);
}

} // namespace gdl::game
