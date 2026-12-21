#pragma once

#include "engine/core/Types.h"

namespace gdl::game {
class ClassUnlocks {
public:
    virtual ~ClassUnlocks() = default;
    virtual void unlockClasses(u16 mask) = 0;
    virtual u16 unlockedClasses() const { return 0; }
};
} // namespace gdl::game
