#include <array>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/CanonicalCopyVisitor.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/packing/CanonicalJsonBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

using test::CanonicalCopyVisitor;
using test::SpecimenForm;
using test::SpecimenValue;

std::string integerText(s64 value) {
    CanonicalJsonBuilder builder;
    builder.addInteger(value);
    return builder.text();
}

std::string decimalText(s64 scaledValue) {
    CanonicalJsonBuilder builder;
    builder.addDecimal(scaledValue);
    return builder.text();
}

std::string stringText(std::string_view characters) {
    CanonicalJsonBuilder builder;
    builder.addString(characters);
    return builder.text();
}

SpecimenValue wholeSchema() {
    const SpecimenValue string = SpecimenValue::of(SpecimenForm::String);
    const SpecimenValue integer = SpecimenValue::of(SpecimenForm::Integer);
    const SpecimenValue decimal = SpecimenValue::of(SpecimenForm::Decimal);
    const SpecimenValue entry = SpecimenValue::withMembers(
        {{JsonKeyRow{.key = "id"}, string},
         {JsonKeyRow{.key = "after"}, decimal},
         {JsonKeyRow{.key = "point"}, SpecimenValue::holding(SpecimenForm::List, decimal)}});
    return SpecimenValue::withMembers(
        {{JsonKeyRow{.key = "format"}, integer},
         {JsonKeyRow{.key = "title"}, string},
         {JsonKeyRow{.key = "on"}, SpecimenValue::of(SpecimenForm::Boolean)},
         {JsonKeyRow{.key = "words"}, SpecimenValue::holding(SpecimenForm::Set, string)},
         {JsonKeyRow{.key = "levels"},
          SpecimenValue::holding(SpecimenForm::Map,
                                 SpecimenValue::holding(SpecimenForm::List, entry))}});
}

} // namespace

TEST_CASE("canonical JSON has a comma between two items and no byte beside its tokens",
          "[addons][packing]") {
    CanonicalJsonBuilder builder;
    CHECK(builder.text().empty());
    builder.beginObject();
    builder.addKey("list");
    builder.beginArray();
    builder.addInteger(1);
    builder.beginArray();
    builder.endArray();
    builder.beginObject();
    builder.endObject();
    builder.addString("a");
    builder.addBoolean(true);
    builder.addBoolean(false);
    builder.addDecimal(5'000);
    builder.endArray();
    builder.addKey("in");
    builder.beginObject();
    builder.addKey("k");
    builder.addString("");
    builder.endObject();
    builder.addKey("n");
    builder.addInteger(-7);
    builder.endObject();
    CHECK(builder.text() == R"({"list":[1,[],{},"a",true,false,0.5],"in":{"k":""},"n":-7})");
}

TEST_CASE("a string that ends in a bracket does not swallow the comma after it",
          "[addons][packing]") {
    CanonicalJsonBuilder builder;
    builder.beginArray();
    builder.addString("[");
    builder.addString("{");
    builder.addString(":");
    builder.addString(",");
    builder.endArray();
    CHECK(builder.text() == R"(["[","{",":",","])");
}

TEST_CASE("a quotation mark and a backslash alone are escaped", "[addons][packing]") {
    CHECK(stringText("Evening Walk") == R"("Evening Walk")");
    CHECK(stringText(R"(a "b" \ c)") == R"("a \"b\" \\ c")");
    CHECK(stringText("/<>&'~") == R"("/<>&'~")");
    CanonicalJsonBuilder builder;
    builder.addKey(R"("\)");
    CHECK(builder.text() == R"("\"\\":)");
}

TEST_CASE("an integer is written with its sign and its digits", "[addons][packing]") {
    CHECK(integerText(0) == "0");
    CHECK(integerText(-1) == "-1");
    CHECK(integerText(9'999'999'999) == "9999999999");
    CHECK(integerText(std::numeric_limits<s64>::min()) == "-9223372036854775808");
}

TEST_CASE("a decimal is written in the shortest spelling of its value", "[addons][packing]") {
    struct Spelling {
        s64 scaledValue = 0;
        std::string_view text;
    };
    constexpr std::array kSpellings{
        Spelling{0, "0"},
        Spelling{1, "0.0001"},
        Spelling{-1, "-0.0001"},
        Spelling{10, "0.001"},
        Spelling{2'500, "0.25"},
        Spelling{-5'000, "-0.5"},
        Spelling{10'000, "1"},
        Spelling{-10'000, "-1"},
        Spelling{100'000, "10"},
        Spelling{120'000, "12"},
        Spelling{1'000'500, "100.05"},
        Spelling{99'999'999'999'999, "9999999999.9999"},
        Spelling{-99'999'999'999'999, "-9999999999.9999"},
        Spelling{std::numeric_limits<s64>::min(), "-922337203685477.5808"},
        Spelling{std::numeric_limits<s64>::max(), "922337203685477.5807"},
    };
    for (const Spelling& spelling : kSpellings) {
        CAPTURE(spelling.scaledValue);
        CHECK(decimalText(spelling.scaledValue) == spelling.text);
    }
}

TEST_CASE("a canonical text that is read and written again is the same text", "[addons][packing]") {
    constexpr std::array<std::string_view, 5> kTexts{
        "{}",
        R"({"format":1,"title":"","on":true,"words":[],"levels":{}})",
        R"({"title":"a \"b\" \\ [c]{,:","on":false,"words":["\"","\\","a"]})",
        R"({"levels":{"base:A1":[],"base:G1":[{"id":"x","after":7200,"point":[-0.5,0,65536]}]}})",
        R"({"format":-9999999999,"levels":{"a":[{},{"after":0.0001},{"point":[10,10.01,-1.1]}]}})",
    };
    const SpecimenValue schema = wholeSchema();
    for (const std::string_view text : kTexts) {
        CAPTURE(text);
        const std::vector<u8> bytes(text.begin(), text.end());
        CanonicalCopyVisitor visitor{CheckedBytesProxy(bytes)};
        CHECK(visitor.visit(schema) == std::nullopt);
        CHECK(visitor.copy() == text);
    }
}

TEST_CASE("every decimal that is written is read back as the same value", "[addons][packing]") {
    const SpecimenValue schema = SpecimenValue::withMembers(
        {{JsonKeyRow{.key = "n"}, SpecimenValue::of(SpecimenForm::Decimal)}});
    constexpr s64 kStep = 7;
    usize same = 0;
    usize written = 0;
    for (s64 scaledValue = -21'000; scaledValue <= 21'000; scaledValue += kStep) {
        const std::string text = R"({"n":)" + decimalText(scaledValue) + "}";
        const std::vector<u8> bytes(text.begin(), text.end());
        JsonShapeDecorator shape = JsonShapeDecorator::overPackageText(CheckedBytesProxy(bytes));
        shape.beginRecord(JsonRecordShape{.rows = schema.rows});
        shape.nextMember();
        same += shape.readDecimal() == scaledValue ? 1 : 0;
        ++written;
    }
    CHECK(same == written);
}
