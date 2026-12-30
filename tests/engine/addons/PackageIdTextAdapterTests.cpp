#include <limits>
#include <optional>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

constexpr usize kDigitsOfAnId = 64;
constexpr std::string_view kDigits = "0123456789abcdef";
constexpr std::string_view kWalk =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";

bool isId(std::string_view text) {
    return PackageIdTextAdapter::fromText(text).has_value();
}

} // namespace

TEST_CASE("a package id is read from its digits, the higher half of a byte first",
          "[addons][package]") {
    PackageId expected;
    expected.bytes.at(0) = 0x0A;
    expected.bytes.at(1) = 0xB1;
    expected.bytes.at(2) = 0x9F;
    expected.bytes.at(30) = 0x70;
    expected.bytes.at(31) = 0xF9;
    const std::string text = "0ab19f" + std::string(54, '0') + "70f9";
    CHECK(PackageIdTextAdapter::fromText(text) == expected);
}

TEST_CASE("a package id is the same one after it was written and read back", "[addons][package]") {
    for (u32 first = 0; first <= std::numeric_limits<u8>::max(); ++first) {
        CAPTURE(first);
        PackageId id;
        u32 next = first;
        for (u8& byte : id.bytes) {
            byte = static_cast<u8>(next++);
        }
        CHECK(PackageIdTextAdapter::fromText(packageIdText(id)) == id);
    }
    const std::optional<PackageId> walk = PackageIdTextAdapter::fromText(kWalk);
    REQUIRE(walk.has_value());
    CHECK(packageIdText(walk.value_or(PackageId{})) == kWalk);
}

TEST_CASE("only a text of 64 digits is a package id", "[addons][package]") {
    for (usize length = 0; length <= 2 * kDigitsOfAnId; ++length) {
        CAPTURE(length);
        CHECK(isId(std::string(length, 'a')) == (length == kDigitsOfAnId));
    }
}

TEST_CASE("only the digits up to nine and the lower-case letters up to f stand in a package id",
          "[addons][package]") {
    for (const usize place : {usize{0}, usize{31}, usize{32}, kDigitsOfAnId - 1}) {
        for (u32 value = 0; value <= std::numeric_limits<u8>::max(); ++value) {
            CAPTURE(place, value);
            const char character = static_cast<char>(value);
            std::string text(kWalk);
            text.at(place) = character;
            CHECK(isId(text) == kDigits.contains(character));
        }
    }
}
