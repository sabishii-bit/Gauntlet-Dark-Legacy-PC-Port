#include "game/scenes/play/PlayCombatFacade.h"

#include <algorithm>
#include <array>

#include "engine/core/Types.h"

namespace gdl::game {
void PlayCombatFacade::setPartyCountOverride(std::optional<s32> count) {
    m_session.sim.partyCountOverride =
        count.has_value() ? std::optional{std::clamp(*count, 1, PlaySessionState::kPlayerCount)}
                          : std::nullopt;
    opponents.setPartyCount(m_session.sim.partyCountOverride);
    if (m_session.open) {
        fixtures.setPlayerCount(m_session.partyCount(static_cast<s32>(m_party.players.size())));
    }
}

void PlayCombatFacade::syncMechanics() {
    mechanics.configure(m_session.services->config != nullptr ? m_session.services->config->game
                                                              : GameOptionsConfig{});
}

void PlayCombatFacade::setCheats(s32 player, const ConsoleCheats& cheats) {
    if (player < 0 || player >= PlaySessionState::kPlayerCount) {
        return;
    }
    m_session.sim.cheats[static_cast<usize>(player)] = cheats;
    opponents.setUnseen(player, cheats.noTarget);
    for (PlayerRuntime& runtime : m_party.players) {
        if (runtime.actor.player() == player) {
            runtime.ghost = cheats.noclip;
        }
    }
}

void PlayCombatFacade::prepareArena(RenderDevice& device, LevelWorld& world,
                                    const GameServices& services, s32 partySize) {
    fixtures.setPlayerCount(partySize);

    opponents.setPartyCount(m_session.sim.partyCountOverride);
    opponents.open({device, world, weapons, effects, m_audio, services.unpackedRoot,
                    services.config != nullptr ? services.config->difficulty.gain() : 1.0f, true},
                   m_party.players);
    opponents.setMechanics(&mechanics);
    if (auto* imported = world.imported()) {
        imported->updateGenerators(opponents.importedGeneratorStates());
    }
    ItemArchive* bossArchive = opponents.bosses().archive();
    const std::array<TextureSet*, 3> arenaTextures{&world.textures(), &world.realmItems().textures,
                                                   bossArchive != nullptr ? &bossArchive->textures
                                                                          : nullptr};
    fixtures.safeRocks().bindAnimations(device, world.items(), arenaTextures);
    if (opponents.bosses().raisesArenaRocks()) {
        fixtures.safeRocks().hideForEruptions();
    }
}
}
