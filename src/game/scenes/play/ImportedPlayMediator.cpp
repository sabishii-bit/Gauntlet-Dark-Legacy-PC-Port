#include "game/scenes/play/ImportedPlayMediator.h"

#include <algorithm>
#include <string>

#include "engine/core/Types.h"

#include "game/widgets/ScrollBox.h"

namespace gdl::game {
void ImportedPlayMediator::suspendForImportedLevel(bool preserveImportedSpeech) {
    if (!preserveImportedSpeech && m_world && m_world->imported()) {
        m_world->imported()->stopSounds();
    }

    m_output.suspendForImport();
}

void ImportedPlayMediator::resumeAfterImportedLevel() {
    if (!m_level.isOpen() || m_world == nullptr) {
        return;
    }
    m_output.resumeAfterImport();
}

bool ImportedPlayMediator::recoverImportedDeparture() {
    auto* imported = m_world ? m_world->imported() : nullptr;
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
    auto* imported = m_world->imported();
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
    m_loot.soundXrayReveals(*imported);
    awardImportedClasses(*imported);

    for (usize i = 0; i < m_party.size(); ++i) {
        const auto& actor = m_party.members()[i].actor;
        subjects[i] = {actor.position(), actor.followPoint(), actor.height() * .5f};
    }
    m_travel.followImportedExit(*imported);
}

void ImportedPlayMediator::holdImportedParty(f32 seconds) {
    auto* imported = m_world->imported();
    if (imported == nullptr) {
        return;
    }
    m_loot.holdChallenge(seconds);
    m_party.holdImportedParty(*imported);
}

bool ImportedPlayMediator::endChallenge() {
    auto* imported = m_world != nullptr ? m_world->imported() : nullptr;
    return imported != nullptr && imported->endChallenge();
}

void ImportedPlayMediator::awardImportedClasses(ImportedLevel& imported) {
    const auto unlocks = imported.takeClassUnlocks();
    if (unlocks.empty()) {
        return;
    }
    u16 announced = 0;
    if (m_party.fixedRoster()) {
        for (const auto& member : m_party.members()) {
            announced |= imported.heldClasses(member.entrySave);
            announced |= member.actor.save().classUnlock;
        }
    } else {
        announced = m_output.unlockedClasses();
    }
    for (const auto& unlock : unlocks) {
        const auto recipient = std::ranges::find_if(m_party.members(), [&](const auto& player) {
            return player.actor.player() == unlock.player;
        });
        if (recipient == m_party.members().end() || unlock.mask == 0) {
            continue;
        }
        m_loot.unlockClasses(static_cast<usize>(recipient - m_party.members().begin()), unlock.mask,
                             unlock.announcedTo(announced));
    }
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
                    m_dialogue.openPages(pages, receipt.scrollStyle);
                } else if (!receipt.scrollKeys) {
                    m_dialogue.openPages(receipt.scrollPages, receipt.scrollStyle);
                }
            }

            const auto index = static_cast<usize>(recipient - m_party.members().begin());
            if (!receipt.helpText.empty() && m_level.services().strings) {
                m_loot.postLines(index, ScrollBox::splitLines(
                                            m_level.services().strings->get(receipt.helpText)));
            }
            m_loot.presentTaken(receipt.offer, receipt.taking, receipt.name, index);
            if (receipt.coinCount) {
                m_loot.showChallengeCount(index, *receipt.coinCount);
            }
        }
    }
}
}
