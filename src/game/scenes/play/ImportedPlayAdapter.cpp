#include "game/scenes/play/ImportedPlayAdapter.h"

#include <algorithm>
#include <string>

#include "engine/core/Types.h"

namespace gdl::game {
void ImportedPlayAdapter::suspendForImportedLevel(bool preserveImportedSpeech) {
    if (!preserveImportedSpeech && m_session.world() && m_session.world()->imported()) {
        m_session.world()->imported()->stopSounds();
    }

    m_output.endRecordedAudio();
    m_output.pauseGameplaySounds();
    m_audio.suspend();
    m_audio.releaseSounds();
}

void ImportedPlayAdapter::resumeAfterImportedLevel() {
    if (!m_session.isOpen() || m_session.world() == nullptr) {
        return;
    }
    m_audio.startMusic(m_session.services().assets, m_session.world()->level() != nullptr
                                                        ? m_session.world()->level()->musicVolume
                                                        : 1.0f);
    m_audio.releaseSounds();
}

bool ImportedPlayAdapter::recoverImportedDeparture() {
    auto* imported = m_session.world() ? m_session.world()->imported() : nullptr;
    if (!m_session.isOpen() || !m_session.leaving() || !imported || !imported->cancelDeparture()) {
        return false;
    }

    m_session.cancelDeparture();
    m_travel.transition.clearAway();
    resumeAfterImportedLevel();
    return true;
}

void ImportedPlayAdapter::advanceImportedLevel(f32 seconds, std::vector<CameraSubject>& subjects,
                                               const SessionInputs::Frame& inputs) {
    auto* imported = m_session.world()->imported();
    if (imported == nullptr) {
        return;
    }
    std::vector<s32> opponentFloors;
    const auto& enemies = m_combat.opponents.enemies();
    for (s32 slot = 0; slot < enemies.most(); ++slot) {
        if (const s32 floor = enemies.floorOf(slot); floor >= 0) {
            opponentFloors.push_back(floor);
        }
    }
    imported->supportOpponents(opponentFloors);
    std::vector<PlayerActor*> standing;
    u32 interactionButtons = 0;
    for (auto& player : m_party.simulation()) {
        if (!player.departed && player.life == PlayerLife::Standing && !player.ghost) {
            standing.push_back(&player.actor);
            const auto seat = player.actor.player();
            if (seat >= 0 && static_cast<usize>(seat) < inputs.size()) {
                const auto& input = inputs[static_cast<usize>(seat)];
                if (input.menu.select || input.attackPressed) {
                    interactionButtons |= 1U << seat;
                }
            }
        }
    }
    imported->interactionButtons(interactionButtons);
    imported->updateParty(standing, seconds,
                          m_session.services().config == nullptr ||
                              m_session.services().config->combat.autoActivateItems);
    m_dialogue.openImportedDialogue();
    imported->affectArea([&](const Vec3& position, f32 radius, f32 damage, u32 flags,
                             std::vector<s32>& opponents) {
        m_combat.opponents.blast(position, radius, damage, opponents, m_party.simulation(), flags);
    });
    applyImportedHazards(*imported);
    presentImportedPickups(*imported);

    for (usize i = 0; i < m_party.size(); ++i) {
        const auto& actor = m_party.members()[i].actor;
        subjects[i] = {actor.position(), actor.followPoint(), actor.height() * .5f};
    }
    if (imported->travelRequested() && !m_session.leaving()) {
        m_session.planDestination({});
        m_session.depart();
        if (!imported->departure()) {
            m_travel.departure.begin(*m_session.device(), m_combat.weapons.textures);
        }
        const auto native = imported->departure();
        if (!native || native->transportSound) {
            m_audio.playNamed(PortalDeparture::kSound, PortalDeparture::kVolume);
        }
    }
}

void ImportedPlayAdapter::holdImportedParty() {
    auto* imported = m_session.world()->imported();
    if (imported == nullptr) {
        return;
    }
    std::vector<PlayerActor*> standing;
    for (auto& player : m_party.simulation()) {
        if (!player.departed && player.life == PlayerLife::Standing && !player.ghost) {
            standing.push_back(&player.actor);
        }
    }
    imported->holdParty(standing);
}

void ImportedPlayAdapter::applyImportedHazards(ImportedLevel& imported) {
    for (const auto& hit : imported.takeHazardHits()) {
        const auto victim = std::ranges::find_if(m_party.simulation(), [&](const auto& runtime) {
            return runtime.actor.player() == hit.player;
        });
        if (victim != m_party.simulation().end()) {
            m_encounter.hurt(static_cast<usize>(victim - m_party.simulation().begin()), hit.damage,
                             hit.poison    ? HurtKind::Gas
                             : hit.pierces ? HurtKind::Pierce
                                           : HurtKind::Blow,
                             hurtSourceOf(hit.impact.flags), hit.impact, hit.armorAbsorbed);
        }
    }
}

void ImportedPlayAdapter::presentImportedPickups(ImportedLevel& imported) {
    for (const auto& receipt : imported.takePickups()) {
        const auto recipient = std::ranges::find_if(m_party.simulation(), [&](const auto& player) {
            return player.actor.player() == receipt.player;
        });
        if (recipient != m_party.simulation().end()) {
            if (!receipt.scrollPages.empty()) {
                if (receipt.scrollKeys && m_session.services().strings) {
                    std::vector<std::string> pages;
                    pages.reserve(receipt.scrollPages.size());
                    for (const auto& key : receipt.scrollPages) {
                        pages.emplace_back(m_session.services().strings->get(key));
                    }
                    m_dialogue.messages.openImported(*m_session.device(), pages,
                                                     m_session.services().strings);
                } else if (!receipt.scrollKeys) {
                    m_dialogue.messages.openImported(*m_session.device(), receipt.scrollPages,
                                                     m_session.services().strings);
                }
            }

            m_session.pickups().presentTaken(
                receipt.offer, receipt.taking, receipt.name,
                static_cast<usize>(recipient - m_party.simulation().begin()), m_party.simulation(),
                m_loot.pickupServices());
        }
    }
}
}
