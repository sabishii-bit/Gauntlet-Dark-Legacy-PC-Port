#include "game/scenes/play/PlayLevelContext.h"
namespace gdl::game {
void PlayLevelContext::invalidateSnapshots() {
    if (m_world && m_world->imported()) {
        m_world->imported()->stopSounds();
    }
    ++m_openGeneration;
}
void PlayLevelContext::disconnect() {
    if (m_links.haptics) {
        m_links.haptics->stopRumble();
    }
    m_links = {};
    m_presentedCanvas.reset();
}
void PlayLevelContext::close() {
    m_world = nullptr;
    m_device = nullptr;
    m_open = false;
}
}
