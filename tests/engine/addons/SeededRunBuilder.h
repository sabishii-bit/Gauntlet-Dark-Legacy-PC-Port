#pragma once

#include "engine/core/Types.h"

namespace gdl::test {

struct SeededRun {
    static constexpr u32 kSeeds = 8;

    u32 mutants = 2'000;
    u32 longMutants = 24;
    u32 ownSeed = 0;
    bool pinned = true;

    bool operator==(const SeededRun& other) const = default;
};

class SeededRunBuilder {
public:
    static SeededRun build(const char* mutants, const char* seed);
    static SeededRun ofThisProcess();
};

} // namespace gdl::test
