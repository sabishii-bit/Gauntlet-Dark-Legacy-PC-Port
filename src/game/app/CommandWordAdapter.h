#pragma once

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gdl::game {

struct CommandWords {
    std::vector<std::string> words;
    std::optional<std::string> unsoundWord;
};

class CommandWordAdapter {
public:
    static CommandWords fromProcess(std::span<const char* const> arguments);
    static CommandWords fromBytes(std::span<const char* const> arguments);
#ifdef _WIN32
    static CommandWords fromUtf16(std::span<const wchar_t* const> arguments);
#endif
};

} // namespace gdl::game
