#pragma once

#include <span>

#include "game/characters/Party.h"

namespace gdl::game {
class PartyStore {
public:
    virtual ~PartyStore() = default;
    virtual void autoSave(std::span<PartyMember> party) = 0;
};
} // namespace gdl::game
