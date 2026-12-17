#include "game/scenes/play/PlayPickupMediator.h"

#include <algorithm>
#include <format>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/party/PlayerPowerups.h"
#include "game/players/ItemPickup.h"

namespace gdl::game {
PartyPickups::Services PlayPickupMediator::pickupServices() {
    return {.world = *m_session.world(),
            .fixtures = m_combat.fixtures(),
            .presentation = m_hudLayer,
            .audio = m_audio,
            .classes = m_party.classes(),
            .sounds = m_session.services().sounds,
            .help = [this](s32 id, usize index) { return m_hudLayer.postHelp(id, index); },
            .openMessage = [this](std::string_view name,
                                  usize page) { return m_dialogue.openMessage(name, page); },
            .challengeCoin = [this](usize item) { collectChallengeCoin(item); },
            .autoActivateItems = m_session.services().config == nullptr ||
                                 m_session.services().config->combat.autoActivateItems};
}

void PlayPickupMediator::beginChallenge() {
    if (!m_session.world()->ref().isSecret()) {
        return;
    }
    PlayerPowerups::restrictToChallenge(m_party.simulation());
    if (m_session.services().levels == nullptr) {
        return;
    }
    s32 index = -1;
    for (const auto& realm : m_session.services().levels->realms()) {
        if (realm.id == LevelRef::kSecretRealm) {
            const auto found = std::ranges::find(realm.levels, m_session.world()->ref().name);
            if (found != realm.levels.end()) {
                index = static_cast<s32>(found - realm.levels.begin());
            }
        }
    }
    std::vector<usize> coins;
    const auto& items = m_session.world()->placedItems();
    for (usize i = 0; i < items.size(); ++i) {
        const auto& item = items.item(i);
        if (item.visible && !item.taken && item.subtype == static_cast<s32>(ItemKind::Gold)) {
            coins.push_back(i);
        }
    }
    const auto* level = m_session.world()->level();
    if (level == nullptr || (level->flags & LevelInfo::kTimed) == 0 ||
        !m_session.challenge().begin(index, level->timeLimit, coins)) {
        log::warn("Secret challenge {} has no time limit; refresh WDATA with gdlunpack",
                  m_session.world()->ref().name);
        return;
    }

    m_audio.borrowBank(m_session.services().unpackedRoot / "audio/SELECT");
    m_hudLayer.bindChallenge();
}

void PlayPickupMediator::collectChallengeCoin(usize item) {
    const usize before = m_session.challenge().coinsLeft();
    const bool won = m_session.challenge().collect(item);
    if (before == m_session.challenge().coinsLeft()) {
        return;
    }
    const std::string icon = PickupHud::challengeCoinIcon(m_session.challenge().rewardClass());
    for (usize index = 0; index < m_party.size(); ++index) {
        const auto& player = m_party.member(index);
        if (player.life == PlayerLife::Standing) {
            m_hudLayer.showCount(player.actor.player(), icon,
                                 static_cast<s32>(m_session.challenge().totalCoins() -
                                                  m_session.challenge().coinsLeft()),
                                 static_cast<s32>(m_session.challenge().totalCoins()));
            if (won) {
                m_party.awardChallenge(index, m_session.challenge().rewardMask());
            }
        }
    }
    if (!won) {
        return;
    }
    m_output.emitOutput(
        PlayOutputJournal::UnlockClassesCommand{m_session.challenge().rewardMask()});
    m_dialogue.openMessage("ALLCOINS", 0);
    m_audio.speakOverScroll("S_SECRETCHAR");
}

bool PlayPickupMediator::updateChallenge(f32 seconds) {
    if (m_session.world()->ref().isSecret()) {
        PlayerPowerups::restrictToChallenge(m_party.simulation());
    }
    for (const s32 second : m_session.challenge().step(seconds)) {
        if (second == 0) {
            m_audio.playNamed("S_SECRETCLOCKEN");
        } else {
            m_audio.playNamed(second % 2 == 0 ? "S_SECRETCLOCK1" : "S_SECRETCLOCK2");
        }
        constexpr s32 kTimeWarning = 8;
        constexpr s32 kCountdown = 5;
        if (second == kTimeWarning) {
            m_audio.playNamed("S_TIMEISRUNNING");
        } else if (second > 0 && second <= kCountdown) {
            m_audio.narrate(std::format("S_COUNT{}", second));
        }
    }
    m_hudLayer.stepChallenge(seconds);
    return m_session.challenge().state() == SecretChallenge::State::Returning;
}

void PlayPickupMediator::resumeFromChallenge(std::span<const PartyMember> party) {
    m_session.clearRequest();
    m_party.restoreChallengeParty(party);
    m_audio.startMusic(m_session.services().assets, m_session.world()->level() != nullptr
                                                        ? m_session.world()->level()->musicVolume
                                                        : 1.0f);
    m_session.resumeLevel();
}

}
