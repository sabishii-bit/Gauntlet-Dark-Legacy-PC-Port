#pragma once

#include <filesystem>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::test {
class LoadTimingCommand {
public:
    struct Sample {
        s32 character;
        s32 color;
        s32 level;
        bool loaded;
        f64 milliseconds;
        usize textures;
        usize bytes;
    };

    static std::vector<Sample> measure(const std::filesystem::path& assets);
    static void execute(const std::filesystem::path& assets, const std::filesystem::path& report);
};
}
