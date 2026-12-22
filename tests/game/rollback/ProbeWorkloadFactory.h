#pragma once

#include <vector>

#include "engine/core/Types.h"

#include "game/rollback/SessionInputs.h"

namespace gdl::test {
struct ProbeOptions;

class ProbeWorkloadFactory {
public:
    explicit ProbeWorkloadFactory(const ProbeOptions& options);
    game::SessionInputs::Frame frame(u32 tick) const;
    std::vector<game::InputCommand> journal(u32 tick) const;

private:
    u32 m_players;
    u32 m_perturbTick;
    bool m_combat;
    bool m_mouse;
};
}
