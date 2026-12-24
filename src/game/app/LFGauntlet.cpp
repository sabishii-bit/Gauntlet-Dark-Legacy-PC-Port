#include "game/app/Gauntlet.h"

#include <stdexcept>

#include "engine/core/Log.h"
#include "game/app/LFProject.h"

#include "game/characters/Party.h"
#include "game/level/LFInstall.h"

namespace gdl::game {
bool Gauntlet::handleProjectTitle() {
    if (!m_options.project) {
        leaveCampaign();
        return false;
    }
    // The editor gets one Local play session. Returning to the title ends that session.
    if (m_campaign) {
        requestQuit();
    } else if (!beginLocal(0)) {
        throw std::runtime_error("Play Project: cannot open character selection");
    }
    return true;
}

bool Gauntlet::beginLocal(s32 player) {
    m_campaign = m_options.project ? m_options.project->takeSession() : m_title.takeCampaign();
    if (m_options.project && !m_campaign) {
        return false;
    }
    if (m_campaign) {
        m_play->world.clear();
        m_services.campaign = &m_campaign->campaign();
        m_services.unpackedRoot = m_campaign->root();
        m_saves.selectCampaign(m_services.campaignKey());
        log::info("Custom: selected {}", m_services.campaignKey());
    }
    if (startPlayerSelect(player)) {
        return true;
    }
    leaveCampaign();
    return false;
}

void Gauntlet::leaveCampaign() {
    if (m_campaign) {
        m_play->scene.close();
        m_play->world.clear();
        m_services.campaign = nullptr;
        m_services.unpackedRoot = m_options.unpackedDirectory;
        m_saves.selectCampaign({});
        m_campaign.reset();
    }
}

usize Gauntlet::creditDeparture(Journey& journey, const LevelRef& left, const LevelInfo* level) {
    if (const auto* stage = m_services.campaignStage(left); stage && stage->added()) {
        if (stage->trackCompletion) {
            auto pending = std::make_unique<LevelWorld>();
            if (m_services.loadLevel(renderDevice(), *pending, journey.destination)) {
                m_services.campaign->complete(left, journey.destination, journey.party);
            }
        }
        return 0;
    }
    return recordLevelBeaten(journey.party, left.realmId, left.index, level ? level->rune : 0,
                             level ? level->legend : 0);
}
}
