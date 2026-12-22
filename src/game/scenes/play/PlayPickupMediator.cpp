#include "game/scenes/play/PlayPickupMediator.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/level/Chests.h"
#include "game/players/ItemPickup.h"

namespace gdl::game {
void PlayPickupMediator::beginChallenge() {
    m_countsLevelStart = false;
    m_controlled = false;
    m_openingSeconds = 0;
    if (const auto* imported = m_level.world()->imported()) {
        beginImportedChallenge(*imported);
        return;
    }
    if (!m_level.world()->ref().isSecret()) {
        return;
    }
    m_party.restrictToChallenge();
    if (m_level.services().levels == nullptr) {
        return;
    }
    s32 index = -1;
    for (const auto& realm : m_level.services().levels->realms()) {
        if (realm.id == LevelRef::kSecretRealm) {
            const auto found = std::ranges::find(realm.levels, m_level.world()->ref().name);
            if (found != realm.levels.end()) {
                index = static_cast<s32>(found - realm.levels.begin());
            }
        }
    }
    std::vector<usize> coins;
    const auto& items = m_level.world()->placedItems();
    for (usize i = 0; i < items.size(); ++i) {
        const auto& item = items.item(i);
        if (item.visible && !item.taken && item.subtype == static_cast<s32>(ItemKind::Gold)) {
            coins.push_back(i);
        }
    }
    const auto* level = m_level.world()->level();
    if (level == nullptr || (level->flags & LevelInfo::kTimed) == 0 ||
        !m_travel.beginChallenge(index, level->timeLimit, coins)) {
        log::warn("Secret challenge {} has no time limit; refresh WDATA with gdlunpack",
                  m_level.world()->ref().name);
        return;
    }

    m_audio.borrowBank(m_level.services().unpackedRoot / "audio/SELECT");
    m_hudLayer.bindChallenge();
}

void PlayPickupMediator::beginImportedChallenge(const ImportedLevel& imported) {
    if (imported.mayUnlockClasses()) {
        m_audio.borrowBank(m_level.services().unpackedRoot / "audio/SECRET");
    }
    const auto challenge = imported.challenge();
    if (!challenge || !m_travel.beginChallengeClock(challenge->rewardClass, challenge->duration)) {
        return;
    }
    m_countsLevelStart = challenge->countsLevelStart;
    m_audio.borrowBank(m_level.services().unpackedRoot / "audio/SELECT");
    m_hudLayer.bindChallenge();
}

void PlayPickupMediator::holdChallenge(f32 seconds) {
    if (m_countsLevelStart && !m_controlled && std::isfinite(seconds) && seconds > 0) {
        m_openingSeconds += seconds;
    }
}

void PlayPickupMediator::showChallengeCount(usize index, const ImportedCoinCount& count) {
    if (index < m_party.size() && count.rewardClass >= 0) {
        m_hudLayer.showCount(m_party.member(index).actor.player(),
                             PickupHud::challengeCoinIcon(count.rewardClass), count.count,
                             count.total);
    }
}

void PlayPickupMediator::unlockClasses(usize index, u16 mask, bool announce) {
    if (index >= m_party.size() || mask == 0) {
        return;
    }
    m_party.awardChallenge(index, mask);
    m_output.emitOutput(PlayOutputFacade::UnlockClassesCommand{mask});
    if (announce) {
        m_dialogue.openMessage("ALLCOINS", 0);
        m_audio.speakOverScroll("S_SECRETCHAR");
    }
}

void PlayPickupMediator::collectChallengeCoin(usize item) {
    const usize before = m_travel.challenge().coinsLeft();
    const bool won = m_travel.collectChallengeCoin(item);
    if (before == m_travel.challenge().coinsLeft()) {
        return;
    }
    const std::string icon = PickupHud::challengeCoinIcon(m_travel.challenge().rewardClass());
    for (usize index = 0; index < m_party.size(); ++index) {
        const auto& player = m_party.member(index);
        if (player.life == PlayerLife::Standing) {
            m_hudLayer.showCount(player.actor.player(), icon,
                                 static_cast<s32>(m_travel.challenge().totalCoins() -
                                                  m_travel.challenge().coinsLeft()),
                                 static_cast<s32>(m_travel.challenge().totalCoins()));
            if (won) {
                m_party.awardChallenge(index, m_travel.challenge().rewardMask());
            }
        }
    }
    if (!won) {
        return;
    }
    m_output.emitOutput(PlayOutputFacade::UnlockClassesCommand{m_travel.challenge().rewardMask()});
    m_dialogue.openMessage("ALLCOINS", 0);
    m_audio.speakOverScroll("S_SECRETCHAR");
}

bool PlayPickupMediator::updateChallenge(f32 seconds, ImportedLevel* imported) {
    if (m_level.world()->ref().isSecret()) {
        m_party.restrictToChallenge();
    }
    auto countdown = std::exchange(m_controlled, true) || !m_countsLevelStart
                         ? std::vector<s32>{}
                         : m_travel.chargeChallenge(m_openingSeconds);
    const auto stepped = m_travel.stepChallenge(seconds);
    countdown.insert(countdown.end(), stepped.begin(), stepped.end());
    for (const s32 second : countdown) {
        if (imported != nullptr && imported->playChallengeCue(second)) {
            continue;
        }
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
    return m_travel.challenge().state() == SecretChallenge::State::Returning;
}

void PlayPickupMediator::resumeFromChallenge(std::span<const PartyMember> party) {
    m_travel.clearRequest();
    m_travel.returnParty(party);
    m_audio.startMusic(m_level.services().assets, m_level.world()->level() != nullptr
                                                      ? m_level.world()->level()->musicVolume
                                                      : 1.0f);
    m_travel.resumeLevel();
}

void PlayPickupMediator::soundXrayReveals(ImportedLevel& imported) {
    for (usize reveal = imported.takeXrayReveals(); reveal > 0; --reveal) {
        if (!imported.playXrayCue()) {
            m_audio.playNamed(Chests::kXraySound);
        }
    }
}
}
