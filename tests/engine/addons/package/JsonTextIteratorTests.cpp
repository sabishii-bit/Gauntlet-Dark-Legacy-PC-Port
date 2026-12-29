#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

std::vector<u8> bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

JsonText wholeOf(std::string_view written) {
    return JsonText{.place = 0, .length = static_cast<u32>(written.size())};
}

std::string charactersOf(std::string_view written) {
    const std::vector<u8> bytes = bytesOf(written);
    std::string out;
    appendCharacters(out, JsonTextIterator(CheckedBytesProxy(bytes), wholeOf(written)));
    return out;
}

bool spelled(std::string_view written, std::string_view word) {
    const std::vector<u8> bytes = bytesOf(written);
    return spells(JsonTextIterator(CheckedBytesProxy(bytes), wholeOf(written)), word);
}

bool ascending(std::string_view left, std::string_view right) {
    const std::vector<u8> leftBytes = bytesOf(left);
    const std::vector<u8> rightBytes = bytesOf(right);
    return comesBefore(JsonTextIterator(CheckedBytesProxy(leftBytes), wholeOf(left)),
                       JsonTextIterator(CheckedBytesProxy(rightBytes), wholeOf(right)));
}

} // namespace

TEST_CASE("the two escapes of a string give the character they stand for", "[addons][package]") {
    CHECK(charactersOf("").empty());
    CHECK(charactersOf("Evening Walk") == "Evening Walk");
    CHECK(charactersOf(R"(\")") == "\"");
    CHECK(charactersOf(R"(\\)") == "\\");
    CHECK(charactersOf(R"(\\\")") == R"(\")");
    CHECK(charactersOf(R"(a \"b\" \\ c)") == R"(a "b" \ c)");
}

TEST_CASE("a string gives its characters one at a time and then nothing", "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"({"a\"b":1})");
    JsonTextIterator characters(CheckedBytesProxy(bytes), JsonText{.place = 2, .length = 4});
    CHECK(characters.next() == u8{'a'});
    CHECK(characters.next() == u8{'"'});
    CHECK(characters.next() == u8{'b'});
    CHECK(characters.next() == std::nullopt);
    CHECK(characters.next() == std::nullopt);
}

TEST_CASE("the characters of a string are added behind what a text already holds",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf("walk");
    std::string out = "evening-";
    appendCharacters(out, JsonTextIterator(CheckedBytesProxy(bytes), wholeOf("walk")));
    CHECK(out == "evening-walk");
}

TEST_CASE("a string is quoted by its characters, each one that may not stand alone escaped",
          "[addons][package]") {
    const auto quoted = [](std::string_view written) {
        const std::vector<u8> bytes = bytesOf(written);
        return quotedText(JsonTextIterator(CheckedBytesProxy(bytes), wholeOf(written)));
    };
    CHECK(quoted("stage-list") == RefusalValue::ofText("stage-list"));
    CHECK(quoted(R"(a\"b)") == RefusalValue::ofText("a%22b"));
    CHECK(quoted(std::string(40, 'a')) == RefusalValue::ofText(std::string(32, 'a')));
}

TEST_CASE("a string is compared with a word by its characters and as a whole",
          "[addons][package]") {
    CHECK(spelled("", ""));
    CHECK(spelled("kind", "kind"));
    CHECK(spelled(R"(\"kind\\)", R"("kind\)"));
    CHECK_FALSE(spelled("kind", ""));
    CHECK_FALSE(spelled("", "kind"));
    CHECK_FALSE(spelled("kin", "kind"));
    CHECK_FALSE(spelled("kinds", "kind"));
    CHECK_FALSE(spelled("Kind", "kind"));
    CHECK_FALSE(spelled("kine", "kind"));
    CHECK_FALSE(spelled(R"(\\)", R"(\\)"));
}

TEST_CASE("two strings are ordered by their characters", "[addons][package]") {
    struct Pair {
        std::string_view lesser;
        std::string_view greater;
    };
    constexpr std::array kPairs{
        Pair{"", "a"},      Pair{"dc", "n64"},  Pair{"a", "ab"},    Pair{"ab", "b"},
        Pair{"a-", "a0"},   Pair{"Z", "a"},     Pair{R"(\")", "#"}, Pair{"!", R"(\")"},
        Pair{"[", R"(\\)"}, Pair{R"(\\)", "]"},
    };
    for (const Pair& pair : kPairs) {
        CAPTURE(pair.lesser, pair.greater);
        CHECK(ascending(pair.lesser, pair.greater));
        CHECK_FALSE(ascending(pair.greater, pair.lesser));
        CHECK_FALSE(ascending(pair.lesser, pair.lesser));
        CHECK_FALSE(ascending(pair.greater, pair.greater));
    }
}

TEST_CASE("two strings are the same when their characters are", "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"(walk,walk,walks,wa\\,wa\")");
    const auto stringAt = [&bytes](u32 place, u32 length) {
        return JsonTextIterator(CheckedBytesProxy(bytes),
                                JsonText{.place = place, .length = length});
    };
    CHECK(isSame(stringAt(0, 4), stringAt(5, 4)));
    CHECK(isSame(stringAt(0, 0), stringAt(5, 0)));
    CHECK_FALSE(isSame(stringAt(0, 4), stringAt(10, 5)));
    CHECK_FALSE(isSame(stringAt(10, 5), stringAt(0, 4)));
    CHECK_FALSE(isSame(stringAt(16, 4), stringAt(21, 4)));
}

TEST_CASE("a string that does not lie inside its document gives no character",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"("walk\)");
    const CheckedBytesProxy document(bytes);
    CHECK_THROWS_AS(JsonTextIterator(document, JsonText{.place = 1, .length = 6}),
                    CheckedAccessError);
    CHECK_THROWS_AS(JsonTextIterator(document, JsonText{.place = 7, .length = 0}),
                    CheckedAccessError);
    JsonTextIterator cutEscape(document, JsonText{.place = 5, .length = 1});
    CHECK_THROWS_AS(cutEscape.next(), CheckedAccessError);
}

TEST_CASE("the characters of a string are read and compared without asking for memory",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"(evening \"walk\")");
    const JsonTextIterator characters(CheckedBytesProxy(bytes), wholeOf(R"(evening \"walk\")"));
    test::AllocationLedgerObserver ledger;
    const bool same = spells(characters, R"(evening "walk")");
    const bool before = comesBefore(characters, characters);
    const test::AllocationAccount account = ledger.finish();
    CHECK(same);
    CHECK_FALSE(before);
    CHECK(account.requests == 0);
}
