#include "game/scenes/play/PlayLevelContext.h"
namespace gdl::game {
void PlayLevelContext::invalidateSnapshots() {
    if (m_world && m_world->imported()) {
        m_world->imported()->stopSounds();
    }
    ++m_openGeneration;
}
void PlayLevelContext::close() {
    m_world = nullptr;
    m_hasDevice = false;
    m_open = false;
}
}
