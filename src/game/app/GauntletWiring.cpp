#include "game/app/Gauntlet.h"

namespace gdl::game {

void Gauntlet::wireServices() {
    m_services.sounds = m_sounds.get();
    m_services.shopStyles = &m_shopStyles;
    m_services.titleBackdrops = &m_titleBackdrops;
    m_services.soundtracks = &m_menuSoundtracks;
    m_services.movieMixer = &m_audio->mixer();
    m_services.assets = m_assets.get();
}

PlayScene::Links Gauntlet::playLinks() {
    return {.haptics = &m_rumble,
            .unlocks = &m_unlocks,
            .stopTimeTotal = &m_stopTimeTotal,
            .gateways = &m_gateways,
            .hudStyles = &m_hudStyles,
            .soundtracks = &m_soundtracks};
}

OnlineRun::Links Gauntlet::onlineLinks() {
    return {.haptics = &m_rumble,
            .unlocks = &m_unlocks,
            .store = &m_partyStore,
            .hudStyles = &m_hudStyles,
            .soundtracks = &m_soundtracks,
            .gateways = &m_gateways,
            .closingTransports = &m_closingTransports};
}

} // namespace gdl::game
