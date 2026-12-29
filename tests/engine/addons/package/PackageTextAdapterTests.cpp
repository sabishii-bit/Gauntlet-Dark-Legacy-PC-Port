#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageTextAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

constexpr std::string_view kPlainCharacters = "abcdefghijklmnopqrstuvwxyz0123456789-_./";

std::string adapted(std::string_view characters) {
    const std::vector<u8> bytes(characters.begin(), characters.end());
    PackageTextAdapter adapter;
    adapter.take(CheckedBytesProxy(bytes));
    return adapter.text();
}

} // namespace

TEST_CASE("only small letters, digits and four marks of a package stand for themselves",
          "[addons][package]") {
    constexpr std::string_view kDigits = "0123456789ABCDEF";
    for (u32 byte = 0; byte <= std::numeric_limits<u8>::max(); ++byte) {
        CAPTURE(byte);
        const char character = static_cast<char>(byte);
        const std::string escaped{'%', kDigits.at(byte / 16), kDigits.at(byte % 16)};
        const bool plain = std::ranges::contains(kPlainCharacters, character);
        CHECK(adapted(std::string(1, character)) == (plain ? std::string(1, character) : escaped));
    }
}

TEST_CASE("text of a package that a terminal or a page would act on is printed as plain marks",
          "[addons][package]") {
    CHECK(adapted("").empty());
    CHECK(adapted("G1") == "%471");
    CHECK(adapted("dc:G1") == "dc%3A%471");
    CHECK(adapted("\x1B[31mred") == "%1B%5B31mred");
    CHECK(adapted("<b>") == "%3Cb%3E");
    CHECK(adapted("a b\n") == "a%20b%0A");
    CHECK(adapted("%41") == "%2541");
    CHECK(adapted("soir\xC3\xA9") == "soir%C3%A9");
}

TEST_CASE("text of a package is cut to 32 characters before any is escaped", "[addons][package]") {
    const std::string kept = "stage-list/stage-list/stage-list";
    CHECK(kept.size() == 32);
    CHECK(adapted(kept.substr(1)) == kept.substr(1));
    CHECK(adapted(kept) == kept);
    CHECK(adapted(kept + "s") == kept);
    CHECK(adapted(std::string(31, 'a') + "GG") == std::string(31, 'a') + "%47");

    std::string longest;
    for (usize character = 0; character < 32; ++character) {
        longest += "%FF";
    }
    CHECK(adapted(std::string(255, '\xFF')) == longest);
}

TEST_CASE("the characters of a package's text can be given one at a time or in pieces",
          "[addons][package]") {
    PackageTextAdapter adapter;
    CHECK(adapter.text().empty());
    adapter.take('d');
    adapter.take('"');
    CHECK(adapter.text() == "d%22");

    const std::array<u8, 20> piece{};
    adapter.take(CheckedBytesProxy(piece));
    adapter.take(CheckedBytesProxy(piece));
    adapter.take('d');

    std::string expected = "d%22";
    for (usize character = 2; character < 32; ++character) {
        expected += "%00";
    }
    CHECK(adapter.text() == expected);
}
