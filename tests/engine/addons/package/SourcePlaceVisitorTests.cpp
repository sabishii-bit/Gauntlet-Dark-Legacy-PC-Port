#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SourcePlaceVisitor.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

std::string placeOf(std::string_view text, u64 place) {
    const std::vector<u8> bytes(text.begin(), text.end());
    SourcePosition position;
    SourcePlaceVisitor(CheckedBytesProxy(bytes)).visit(position, place);
    return std::to_string(position.line) + ":" + std::to_string(position.column);
}

} // namespace

TEST_CASE("a place is a line and a column from one, and a line feed ends its line",
          "[addons][package]") {
    CHECK(placeOf("", 0) == "1:1");
    CHECK(placeOf("abc", 0) == "1:1");
    CHECK(placeOf("abc", 3) == "1:4");
    CHECK(placeOf("a\r\nb\n\nc", 1) == "1:2");
    CHECK(placeOf("a\r\nb\n\nc", 2) == "1:3");
    CHECK(placeOf("a\r\nb\n\nc", 3) == "2:1");
    CHECK(placeOf("a\r\nb\n\nc", 5) == "3:1");
    CHECK(placeOf("a\r\nb\n\nc", 7) == "4:2");
    CHECK(placeOf("a\tb\xC3\xA9z", 5) == "1:6");
}

TEST_CASE("a place far into a text is found from the stride before it", "[addons][package]") {
    std::string text;
    for (usize line = 0; line < 3'000; ++line) {
        text += "1234\r\n";
    }
    for (const usize place : {usize{0}, SourcePlaceVisitor::kStride - 1,
                              SourcePlaceVisitor::kStride, SourcePlaceVisitor::kStride + 1,
                              3 * SourcePlaceVisitor::kStride, text.size() - 1, text.size()}) {
        CAPTURE(place);
        CHECK(placeOf(text, place) ==
              std::to_string(place / 6 + 1) + ":" + std::to_string(place % 6 + 1));
    }
    const std::string oneLine(2 * SourcePlaceVisitor::kStride, 'a');
    CHECK(placeOf(oneLine, oneLine.size()) == "1:8193");
}

TEST_CASE("a refusal keeps its rank when it is given its line, and one without a place has none",
          "[addons][package]") {
    const std::vector<u8> bytes{'{', '\n', '}'};
    const SourcePlaceVisitor places{CheckedBytesProxy(bytes)};
    PackageRefusal refusal{.place = 2, .source = SourcePosition{.rank = {4, 2}}};
    places.visit(refusal);
    CHECK(refusal.source == SourcePosition{.line = 2, .column = 1, .rank = {4, 2}});
    PackageRefusal placeless;
    places.visit(placeless);
    CHECK(placeless == PackageRefusal{});
}

TEST_CASE("a place beyond the end of the text is a fault of the asker", "[addons][package]") {
    CHECK_THROWS_AS(placeOf("abc", 4), CheckedAccessError);
    CHECK_THROWS_AS(placeOf("abc", u64{1} << 40), CheckedAccessError);
}
