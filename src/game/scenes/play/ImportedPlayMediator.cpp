#include "game/scenes/play/ImportedPlayMediator.h"

#include <algorithm>
#include <string>

#include "engine/core/Types.h"

namespace gdl::game {
void ImportedPlayMediator::suspendForImportedLevel(bool preserveImportedSpeech) {
    if (!preserveImportedSpeech && m_level.world() && m_level.world()->imported()) {
        m_level.world()->imported()->stopSounds();
    }

    m_output.suspendForImport();
}

void ImportedPlayMediator::resumeAfterImportedLevel() {
    if (!m_level.isOpen() || m_level.world() == nullptr) {
        return;
    }
    m_output.resumeAfterImport();
}

bool ImportedPlayMediator::recoverImportedDeparture() {
    auto* imported = m_level.world() ? m_level.world()->imported() : nullptr;
    if (!m_level.isOpen() || !m_travel.leaving() || !imported || !imported->cancelDeparture()) {
        return false;
    }

    m_travel.cancelDeparture();
    m_travel.uncover();
    resumeAfterImportedLevel();
    return true;
}

void ImportedPlayMediator::advanceImportedLevel(f32 seconds, std::vector<CameraSubject>& subjects,
                                                const SessionInputs::Frame& inputs) {
    auto* imported = m_level.world()->imported();
    if (imported == nullptr) {
        return;
    }
    const auto opponentFloors = m_encounter.opponentFloors();
    imported->supportOpponents(opponentFloors);
    m_party.updateImported(*imported, seconds, inputs);
    m_dialogue.openImportedDialogue();
    imported->affectArea(
        [&](const Vec3& position, f32 radius, f32 damage, u32 flags, std::vector<s32>& opponents) {
            m_encounter.blastOpponents(position, radius, damage, opponents, flags);
        });
    applyImportedHazards(*imported);
    presentImportedPickups(*imported);

    for (usize i = 0; i < m_party.size(); ++i) {
        const auto& actor = m_party.members()[i].actor;
        subjects[i] = {actor.position(), actor.followPoint(), actor.height() * .5f};
    }
    m_travel.followImportedExit(*imported);
}

void ImportedPlayMediator::holdImportedParty() {
    auto* imported = m_level.world()->imported();
    if (imported == nullptr) {
        return;
    }
    m_party.holdImportedParty(*imported);
}

void ImportedPlayMediator::applyImportedHazards(ImportedLevel& imported) {
    for (const auto& hit : imported.takeHazardHits()) {
        const auto victim = std::ranges::find_if(m_party.members(), [&](const auto& runtime) {
            return runtime.actor.player() == hit.player;
        });
        if (victim != m_party.members().end()) {
            m_encounter.hurt(static_cast<usize>(victim - m_party.members().begin()), hit.damage,
                             hit.poison    ? HurtKind::Gas
                             : hit.pierces ? HurtKind::Pierce
                                           : HurtKind::Blow,
                             hurtSourceOf(hit.impact.flags), hit.impact, hit.armorAbsorbed);
        }
    }
}

void ImportedPlayMediator::presentImportedPickups(ImportedLevel& imported) {
    for (const auto& receipt : imported.takePickups()) {
        const auto recipient = std::ranges::find_if(m_party.members(), [&](const auto& player) {
            return player.actor.player() == receipt.player;
        });
        if (recipient != m_party.members().end()) {
            if (!receipt.scrollPages.empty()) {
                if (receipt.scrollKeys && m_level.services().strings) {
                    std::vector<std::string> pages;
                    pages.reserve(receipt.scrollPages.size());
                    for (const auto& key : receipt.scrollPages) {
                        pages.emplace_back(m_level.services().strings->get(key));
                    }
                    m_dialogue.openPages(pages);
                } else if (!receipt.scrollKeys) {
                    m_dialogue.openPages(receipt.scrollPages);
                }
            }

            m_party.presentTaken(receipt.offer, receipt.taking, receipt.name,
                                 static_cast<usize>(recipient - m_party.members().begin()),
                                 m_loot.pickupServices());
        }
    }
}
}
