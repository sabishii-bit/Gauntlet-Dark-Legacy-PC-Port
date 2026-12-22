#include <memory>
#include <optional>
#include <utility>

#include "engine/core/Types.h"

#include "expansions/dreamcast/level/LegendsDreamcastCoinRoomStrategy.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsLocalValues.h"

namespace gdl::game {

struct LegendsLevel::LocalState final : ImportedLevel::Memento {
    using Level = LegendsLevel;
    using Visit = LegendsDreamcastBossVisit;

    const LegendsLevel* owner = nullptr;
    std::weak_ptr<LegendsAdviceState> adviceBinding;
    LegendsAdviceState advice;
    std::optional<LegendsDreamcastCoinRoomStrategy> dreamcastCoins;
    std::shared_ptr<LegendsSceneAdapter::Memento> scene;
    LegendsLocalValues<Level, &Level::m_classUnlocks, &Level::m_heldClassesGranted,
                       &Level::m_secretClasses, &Level::m_coinRoomReturn, &Level::m_openingVoice,
                       &Level::m_coinRoomStarted, &Level::m_secretEntry, &Level::m_xrayReveals>
        discoveries;
    LegendsLocalValues<Level, &Level::m_entranceSeconds, &Level::m_camera,
                       &Level::m_dreamcastCamera, &Level::m_dreamcastTowerCamera,
                       &Level::m_dreamcastArenaCamera, &Level::m_dreamcastBossSubject,
                       &Level::m_dreamcastRange, &Level::m_cameraTickSeconds, &Level::m_cameraReady>
        view;
    LegendsLocalValues<Level, &Level::m_sumner, &Level::m_dreamcastSumner, &Level::m_podiumContacts,
                       &Level::m_ceremonyParty, &Level::m_hintProgress, &Level::m_dialogue,
                       &Level::m_dialogueOpen, &Level::m_interactionButtons,
                       &Level::m_shopRequested, &Level::m_historyMilestone,
                       &Level::m_endingPageOwed, &Level::m_entrySpeechPending,
                       &Level::m_exitReminder, &Level::m_exitSpeechPlayed>
        conversation;
    LegendsLocalValues<Level, &Level::m_destination, &Level::m_departureFailed,
                       &Level::m_departureSeconds, &Level::m_previousDepartureSeconds,
                       &Level::m_pickups, &Level::m_deathDrainContact, &Level::m_blasts,
                       &Level::m_hazardHits, &Level::m_trapArmor, &Level::m_visitors,
                       &Level::m_bossDefeated, &Level::m_bossDepartureSeconds>
        play;
    LegendsLocalValues<
        Visit, &Visit::m_state, &Visit::m_skinFrame, &Visit::m_player, &Visit::m_runePlayer,
        &Visit::m_hiddenRunes, &Visit::m_previousFrame, &Visit::m_previousGeneration,
        &Visit::m_previousRuneFrame, &Visit::m_previousRuneGeneration, &Visit::m_previousOpacity,
        &Visit::m_position, &Visit::m_anchor, &Visit::m_yaw, &Visit::m_previousYaw,
        &Visit::m_players, &Visit::m_facingPlayer, &Visit::m_tickFraction, &Visit::m_speechTicks>
        visit;
    TextureAnimator::Clock textures;
    EffectTrees::LocalSnapshot rewards;
};

void LegendsLevel::saveLocal(std::shared_ptr<ImportedLevel::Memento>& saved) const {
    auto* state = dynamic_cast<LocalState*>(saved.get());
    if (!state || saved.use_count() != 1 || state->owner != this) {
        auto replacement = std::make_shared<LocalState>();
        state = replacement.get();
        saved = std::move(replacement);
    }
    state->owner = nullptr;
    adapter().saveLocal(state->scene);
    state->adviceBinding = m_advice;
    state->advice = *m_advice;
    if (const auto* coins =
            dynamic_cast<const LegendsDreamcastCoinRoomStrategy*>(m_coinRoom.get())) {
        state->dreamcastCoins = *coins;
    } else {
        state->dreamcastCoins.reset();
    }
    state->discoveries.save(*this);
    state->view.save(*this);
    state->conversation.save(*this);
    state->play.save(*this);
    state->visit.save(m_dreamcastVisit);
    state->textures = m_dreamcastVisit.m_textures.clock();
    m_dreamcastVisit.m_rewards.saveLocal(state->rewards);
    state->owner = this;
}

bool LegendsLevel::canRestoreLocal(const ImportedLevel::Memento& saved) const {
    const auto* state = dynamic_cast<const LocalState*>(&saved);
    const auto* coins = dynamic_cast<const LegendsDreamcastCoinRoomStrategy*>(m_coinRoom.get());
    return state != nullptr && state->owner == this && state->scene &&
           state->dreamcastCoins.has_value() == (coins != nullptr) &&
           state->adviceBinding.lock() == m_advice &&
           m_dreamcastVisit.m_rewards.canRestoreLocal(state->rewards) &&
           adapter().canRestoreLocal(*state->scene);
}

bool LegendsLevel::restoreLocal(const ImportedLevel::Memento& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    const auto& state = dynamic_cast<const LocalState&>(saved);
    if (!m_world.adapter()->restoreLocal(*state.scene) ||
        !m_dreamcastVisit.m_rewards.restoreLocal(state.rewards)) {
        return false;
    }
    for (const usize node : m_dreamcastVisit.m_hiddenRunes) {
        m_dreamcastVisit.m_runeModel.setMeshAlpha(node, 1);
    }
    *m_advice = state.advice;
    if (state.dreamcastCoins) {
        dynamic_cast<LegendsDreamcastCoinRoomStrategy&>(*m_coinRoom) = *state.dreamcastCoins;
    }
    state.discoveries.restore(*this);
    state.view.restore(*this);
    state.conversation.restore(*this);
    state.play.restore(*this);
    state.visit.restore(m_dreamcastVisit);
    m_dreamcastVisit.m_textures.restoreClock(state.textures);
    clearPendingSounds();
    return true;
}

}
