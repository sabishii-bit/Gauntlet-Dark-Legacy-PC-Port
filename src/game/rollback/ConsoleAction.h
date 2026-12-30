#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Types.h"

#include "game/rollback/SharedConsoleWords.h"

namespace gdl::game {

/** A bounded console mutation admitted by the host, then recorded as a one-shot input.
 * The seat is the player the command speaks for, not the input seat carrying it.
 * Parsing command arguments and applying them belongs to the native scene. */
struct ConsoleAction {
    static constexpr usize kMaxLine = 160;
    u8 seat = 0;
    std::string line;

    bool admitted() const {
        if (seat >= 4 || line.empty() ||
            !std::ranges::all_of(line, [](unsigned char c) { return c >= 32 && c <= 126; })) {
            return false;
        }
        std::string_view rest{line};
        const SharedConsoleWord* verb = findSharedConsoleWord(takeLoweredWord(rest));
        return verb != nullptr &&
               (verb->localForm.empty() || takeLoweredWord(rest) != verb->localForm);
    }
    /** What the wire carries: an admitted line of at most kMaxLine characters. */
    bool valid() const { return line.size() <= kMaxLine && admitted(); }
    bool hasPlacementTail() const {
        constexpr usize kFewestWords = 10;
        constexpr usize kPlaceWordFromTheEnd = 9;
        constexpr usize kOriginWordFromTheEnd = 4;
        std::vector<std::string> words;
        std::string_view rest{line};
        for (std::string word = takeLoweredWord(rest); !word.empty();
             word = takeLoweredWord(rest)) {
            words.push_back(std::move(word));
        }
        return words.size() >= kFewestWords && words.front() == "spawn" &&
               words[words.size() - kPlaceWordFromTheEnd] == "at" &&
               words[words.size() - kOriginWordFromTheEnd] == "by";
    }
    bool operator==(const ConsoleAction&) const = default;

private:
    static std::string takeLoweredWord(std::string_view& rest) {
        const auto begin = rest.find_first_not_of(' ');
        if (begin == std::string_view::npos) {
            rest = {};
            return {};
        }
        rest.remove_prefix(begin);
        const auto end = rest.find(' ');
        std::string word{rest.substr(0, end)};
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end);
        for (char& c : word) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return word;
    }
};

} // namespace gdl::game
