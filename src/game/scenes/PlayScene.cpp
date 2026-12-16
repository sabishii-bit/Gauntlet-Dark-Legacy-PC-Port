#include "game/scenes/PlayScene.h"

#include <stdexcept>
#include <utility>

#include "engine/core/Types.h"

#include "game/scenes/ConsoleStage.h"

namespace gdl::game {
std::filesystem::path PlayScene::costumeDirectory(const std::filesystem::path& unpackedRoot,
                                                  const CharacterSave& save) {
    return PlayerFigure::costumeDirectory(unpackedRoot, save);
}

PlayOutcome PlayScene::update(f64 deltaSeconds, const Inputs& inputs) {
    return step(deltaSeconds, inputs, {}).outcome;
}

void PlayScene::settlePresentation() {
    if (!m_session.open) {
        return;
    }
    m_output.settleSoundtrack(false);

    const std::string_view look = m_hudLayer.configuredHudStyle();
    if (m_hudLayer.hudStyle.unsettled(look)) {
        m_session.device->waitIdle();
        m_hudLayer.hudStyle.settle(look, *m_session.device, m_hudLayer.darkLegacyHud,
                                   m_hudLayer.hudMembers());
    }
}

PlayScene::LocalStep PlayScene::step(f64 deltaSeconds, const Inputs& inputs,
                                     std::span<const ConsoleAction> actions) {
    if (m_audio.recordingSounds()) {
        throw std::logic_error("Recorded scene audio requires explicit tick and output ownership");
    }
    if (m_session.open) {
        settlePresentation();
        for (s32 seat = 0; seat < kPlayerCount; ++seat) {
            m_hudLayer.browseHud(seat, inputs[static_cast<usize>(seat)].selector);
        }
    }

    auto recorded = advanceStep(1, 1, deltaSeconds, inputs, actions, ConsolePlay::Offline);
    if (m_session.world && m_session.services->sounds && m_session.world->imported()) {
        const Vec3 listener = m_party.players.empty() ? m_cameras.simulationCamera().position
                                                      : m_party.players.front().actor.position();
        m_session.world->imported()->playSounds(*m_session.services->sounds, listener);
        if (const auto duck = m_session.world->imported()->ambientMusicDuck()) {
            m_audio.duckAmbientMusic(duck->seconds, duck->scale);
        }
    }
    for (const auto& event : recorded.journal.events) {
        const auto kind = event.policy == OutputLedger::Policy::Confirmed
                              ? OutputLedger::ActionKind::Commit
                              : OutputLedger::ActionKind::Present;
        m_output.dispatchOutput({kind, event});
    }
    return {recorded.outcome, std::move(recorded.consoleReplies)};
}

PlayScene::RecordedStep PlayScene::recordStep(u64 epoch, u64 tick, f64 deltaSeconds,
                                              const Inputs& inputs,
                                              std::span<const ConsoleAction> actions) {
    return advanceStep(epoch, tick, deltaSeconds, inputs, actions, ConsolePlay::Shared);
}

PlayScene::RecordedStep PlayScene::advanceStep(u64 epoch, u64 tick, f64 deltaSeconds,
                                               const Inputs& inputs,
                                               std::span<const ConsoleAction> actions,
                                               ConsolePlay play) {
    return m_output.record(epoch, tick, inputs, [&](RecordedStep& result) {
        for (const auto& action : actions) {
            ConsoleStage stage(m_session, m_party, m_combat, m_console, m_cameras, m_encounter,
                               play);
            result.consoleReplies.push_back({action.seat, stage.apply(action)});
        }
        if (m_session.sim.consoleTravel) {
            result.outcome = PlayOutcome::Travel;
        } else {
            m_console.advanceConsoleFlight(deltaSeconds, inputs);
            Inputs gameplayInputs = inputs;
            for (s32 seat = 0; seat < kPlayerCount; ++seat) {
                if (m_session.cheats(seat).noclip) {
                    gameplayInputs[static_cast<usize>(seat)] = {};
                }
            }
            result.outcome = m_tick.advanceNative(deltaSeconds, gameplayInputs);
        }
        if (m_session.open) {
            m_encounter.holdHealthToLimit();

            m_rendering.gatherLights();
        }
    });
}
}
