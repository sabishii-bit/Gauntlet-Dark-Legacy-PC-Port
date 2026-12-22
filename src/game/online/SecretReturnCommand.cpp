#include "game/online/SecretReturnCommand.h"

#include <algorithm>

#include "engine/core/Types.h"

#include "game/online/ExpansionStages.h"
#include "game/scenes/PlayScene.h"

namespace gdl::game {
void SecretReturnCommand::execute(PlayScene& scene, f32& sharedStopTime) const {
    sharedStopTime = stopTimeTotal;
    for (const auto& player : scene.participants()) {
        const auto seat = player.actor.player();
        if (std::ranges::find(members, seat, &PartyMember::player) == members.end()) {
            scene.cull(seat);
        }
    }
    if (!ExpansionStages::resumeParent(scene, members)) {
        scene.resumeFromChallenge(members);
    }
    for (usize seat = 0; seat < cheats.size(); ++seat) {
        scene.setCheats(static_cast<s32>(seat), cheats[seat]);
    }
    if (relocation) {
        scene.relocate(*relocation);
    }
}
}
