#include <array>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "game/app/CommandWordAdapter.h"

namespace {

using namespace gdl::game;
using Words = std::vector<std::string>;

} // namespace

TEST_CASE("the words of a line in bytes pass unchanged and without the program's name",
          "[game][addons][command-words]") {
    const std::array given{"gauntlet", "--addon-check", "", "caf\xC3\xA9 \xF0\x9F\x98\x80",
                           "d\xFF.json"};
    const CommandWords line = CommandWordAdapter::fromBytes(given);
    CHECK(line.words == Words{"--addon-check", "", "caf\xC3\xA9 \xF0\x9F\x98\x80", "d\xFF.json"});
    CHECK_FALSE(line.unsoundWord.has_value());
}

TEST_CASE("a line without even the program's name has no words", "[game][addons][command-words]") {
    const CommandWords line = CommandWordAdapter::fromBytes({});
    CHECK(line.words.empty());
    CHECK_FALSE(line.unsoundWord.has_value());
}

#ifdef _WIN32

TEST_CASE("sound words in UTF-16 become the same words in UTF-8", "[game][addons][command-words]") {
    const std::array given{L"gauntlet",          L"--addon-check", L"",
                           L"caf\x00E9 \x20AC",  L"\xD83D\xDE00",  L"a\xD83D\xDE00\xDBFF\xDFFFz",
                           L"\xD7FF\xE000\xFFFD"};
    const CommandWords line = CommandWordAdapter::fromUtf16(given);
    CHECK(line.words == Words{"--addon-check", "", "caf\xC3\xA9 \xE2\x82\xAC", "\xF0\x9F\x98\x80",
                              "a\xF0\x9F\x98\x80\xF4\x8F\xBF\xBFz",
                              "\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBD"});
    CHECK_FALSE(line.unsoundWord.has_value());
}

TEST_CASE("a surrogate that stands alone makes its word unsound", "[game][addons][command-words]") {
    struct Case {
        const wchar_t* given;
        std::string shown;
    };
    const std::array cases{
        Case{L"\xD800", "\xEF\xBF\xBD"},
        Case{L"\xDC00", "\xEF\xBF\xBD"},
        Case{L"d\xD800.json", "d\xEF\xBF\xBD.json"},
        Case{L"d\xDFFF.json", "d\xEF\xBF\xBD.json"},
        Case{L"\xDE00\xD83D", "\xEF\xBF\xBD\xEF\xBF\xBD"},
        Case{L"\xD83D\xD83D\xDE00", "\xEF\xBF\xBD\xF0\x9F\x98\x80"},
        Case{L"\xD83D\xDE00\xDE00", "\xF0\x9F\x98\x80\xEF\xBF\xBD"},
    };
    for (const Case& word : cases) {
        CAPTURE(word.shown);
        const CommandWords line =
            CommandWordAdapter::fromUtf16(std::array{L"gauntlet", L"--addon-check", word.given});
        CHECK(line.words == Words{"--addon-check", word.shown});
        CHECK(line.unsoundWord == word.shown);
    }
}

TEST_CASE("the first of several unsound words is named and the others keep their places",
          "[game][addons][command-words]") {
    const CommandWords line = CommandWordAdapter::fromUtf16(
        std::array{L"gauntlet", L"--addon-pack", L"one\xD800", L"\xDC00two", L"--report", L"r"});
    CHECK(line.words ==
          Words{"--addon-pack", "one\xEF\xBF\xBD", "\xEF\xBF\xBDtwo", "--report", "r"});
    CHECK(line.unsoundWord == "one\xEF\xBF\xBD");
}

TEST_CASE("the program's own name is no word of the line, sound or not",
          "[game][addons][command-words]") {
    const CommandWords line =
        CommandWordAdapter::fromUtf16(std::array{L"g\xD800", L"--addon-check"});
    CHECK(line.words == Words{"--addon-check"});
    CHECK_FALSE(line.unsoundWord.has_value());
    CHECK(CommandWordAdapter::fromUtf16({}).words.empty());
}

#else

TEST_CASE("the words of the running program are the ones it was given",
          "[game][addons][command-words]") {
    const CommandWords line = CommandWordAdapter::fromProcess(std::array{"gauntlet", "d\xFF.json"});
    CHECK(line.words == Words{"d\xFF.json"});
    CHECK_FALSE(line.unsoundWord.has_value());
}

#endif
