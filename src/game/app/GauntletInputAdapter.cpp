#include "game/app/GauntletInputAdapter.h"

#include <array>
#include <optional>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/app/Gauntlet.h"
#include "game/app/OnlineRun.h"
#include "game/config/ControlProfiles.h"
#include "game/party/PlayInputReader.h"
#include "game/scenes/PlayScene.h"
#include "game/widgets/SceneInput.h"

namespace gdl::game {
namespace {

class OfflineAim final : public PlayInputReader::Aim {
public:
    explicit OfflineAim(const PlayScene& scene) : m_scene(scene) {}
    std::optional<Vec3> toward(s32 inputSlot, Vec2 cursor) const override {
        if (const auto* actor = m_scene.actor(inputSlot)) {
            return m_scene.cursorAim(cursor, actor->position());
        }
        return std::nullopt;
    }

private:
    const PlayScene& m_scene;
};

class OnlineAim final : public PlayInputReader::Aim {
public:
    explicit OnlineAim(const OnlineRun& run) : m_run(run) {}
    std::optional<Vec3> toward(s32 inputSlot, Vec2 cursor) const override {
        return m_run.cursorAim(inputSlot, cursor);
    }

private:
    const OnlineRun& m_run;
};

}

s32 GauntletInputAdapter::dialogueSlot(s32 owner, std::span<const std::optional<u8>> seats) {
    for (usize slot = 0; slot < seats.size(); ++slot) {
        if (seats[slot] && *seats[slot] == owner) {
            return static_cast<s32>(slot);
        }
    }
    return -1;
}

PlayScene::Inputs Gauntlet::readPlayInputs(f64 deltaSeconds, const SceneInput& sceneInput) {
    if (!m_online) {
        return m_playInput.read(sceneInput, deltaSeconds, OfflineAim{m_play->scene},
                                m_play->scene.hintScrollOwner());
    }
    std::array<std::optional<u8>, kInputSlots> seats{};
    const s32 owner = m_online->hintScrollSeat();
    if (owner >= 0) {
        for (usize slot = 0; slot < seats.size(); ++slot) {
            seats[slot] = m_online->consoleSeat(static_cast<s32>(slot));
        }
    }
    PlayScene::Inputs inputs = m_playInput.read(sceneInput, deltaSeconds, OnlineAim{*m_online},
                                                GauntletInputAdapter::dialogueSlot(owner, seats));
    for (s32 slot = 0; slot < PlayScene::kPlayerCount; ++slot) {
        inputs[static_cast<usize>(slot)].consoleFlight = consoleFlight(slot, deltaSeconds, false);
    }
    return inputs;
}

}
