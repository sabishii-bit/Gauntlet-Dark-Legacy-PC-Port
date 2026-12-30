#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/lane/LaneTail.h"
#include "engine/core/Types.h"

namespace gdl::test {

struct MalformedLaneTail {
    std::string name;
    std::string line;
    LaneTailFault fault = LaneTailFault::None;
};

struct SoundLaneTail {
    std::string name;
    std::string line;
    LaneTail tail;
};

class LaneTailCorpusFactory {
public:
    static constexpr std::string_view kPlainLine =
        "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 3 0";
    static constexpr std::string_view kCritterLine = "spawn critter golem at 0 0 0 0 by 0 0 0";

    static std::vector<MalformedLaneTail> malformed();
    static std::vector<SoundLaneTail> sound();

    static std::string longestFormedLine();
    static std::string soundLineOf(usize length);
    static std::vector<u8> bytesOf(std::string_view line);
};

} // namespace gdl::test
