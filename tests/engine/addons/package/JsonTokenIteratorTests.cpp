#include <array>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/JsonTokenIterator.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kEveryForm =
    R"({"id":"a\"b","on":true,"off":false,"n":-12,"d":0.25,"list":[1,[],{}],"in":{"k":"v"}})";
constexpr std::string_view kWhiteSpace = " \t\n\r";
constexpr std::string_view kStructure = "{}[]:,";
constexpr usize kMemberPlace = 5;
constexpr std::array kForms{AddonWord::Object,  AddonWord::Array,   AddonWord::String,
                            AddonWord::Integer, AddonWord::Decimal, AddonWord::Boolean};

std::vector<u8> bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

JsonTokenIterator tokensOf(const std::vector<u8>& bytes) {
    return JsonTokenIterator::overPackageText(CheckedBytesProxy(bytes));
}

JsonTokenIterator sourceTokensOf(const std::vector<u8>& bytes) {
    return JsonTokenIterator::overSourceText(CheckedBytesProxy(bytes));
}

Refusal refusalOfSource(std::string_view text) {
    const std::vector<u8> bytes = bytesOf(text);
    JsonTokenIterator tokens = sourceTokensOf(bytes);
    if (tokens.passValue()) {
        tokens.endDocument();
    }
    return tokens.refusal();
}

RefusalValue textValue(std::string_view text) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = std::string(text)};
}

Refusal fault(AddonCode code, usize place) {
    return PackageRefusal{.code = code, .place = place};
}

Refusal byteFault(AddonCode code, usize place, char byte) {
    return PackageRefusal{.code = code,
                          .place = place,
                          .values = {RefusalValue{.form = RefusalValueForm::Integer,
                                                  .integer = static_cast<u8>(byte)}}};
}

Refusal numberFault(usize place, AddonWord reason) {
    return PackageRefusal{.code = AddonCode::JsonNumber,
                          .place = place,
                          .values = {RefusalValue{.form = RefusalValueForm::Word, .word = reason}}};
}

Refusal typeFault(usize place, std::string_view key, AddonWord expected) {
    return PackageRefusal{
        .code = AddonCode::JsonType,
        .place = place,
        .values = {textValue(key), RefusalValue{.form = RefusalValueForm::Word, .word = expected}}};
}

void read(JsonTokenIterator& tokens, AddonWord form) {
    switch (form) {
    case AddonWord::Object:
        if (tokens.beginObject()) {
            tokens.nextKey();
        }
        return;
    case AddonWord::Array:
        if (tokens.beginArray()) {
            tokens.nextElement();
        }
        return;
    case AddonWord::String: tokens.readString(); return;
    case AddonWord::Integer: tokens.readInteger(); return;
    case AddonWord::Decimal: tokens.readDecimal(); return;
    default: tokens.readBoolean(); return;
    }
}

Refusal refusalOfMember(std::string_view value, AddonWord asked) {
    const std::vector<u8> bytes = bytesOf(R"({"n":)" + std::string(value) + "}");
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    read(tokens, asked);
    tokens.nextKey();
    tokens.endDocument();
    return tokens.refusal();
}

Refusal refusalOfListMember(std::string_view value) {
    const std::vector<u8> bytes = bytesOf(R"({"n":)" + std::string(value) + "}");
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    tokens.beginArray();
    while (tokens.nextElement()) {
        tokens.readInteger();
    }
    tokens.nextKey();
    tokens.endDocument();
    return tokens.refusal();
}

Refusal refusalOfIntegers(std::string_view text) {
    const std::vector<u8> bytes = bytesOf(text);
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    while (tokens.nextKey().has_value()) {
        tokens.readInteger();
    }
    tokens.endDocument();
    return tokens.refusal();
}

Refusal refusalOfEveryForm(std::string_view text) {
    const std::vector<u8> bytes = bytesOf(text);
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    tokens.readString();
    tokens.nextKey();
    tokens.readBoolean();
    tokens.nextKey();
    tokens.readBoolean();
    tokens.nextKey();
    tokens.readInteger();
    tokens.nextKey();
    tokens.readDecimal();
    tokens.nextKey();
    tokens.beginArray();
    tokens.nextElement();
    tokens.readInteger();
    tokens.nextElement();
    tokens.beginArray();
    tokens.nextElement();
    tokens.nextElement();
    tokens.beginObject();
    tokens.nextKey();
    tokens.nextElement();
    tokens.nextKey();
    tokens.beginObject();
    tokens.nextKey();
    tokens.readString();
    tokens.nextKey();
    tokens.nextKey();
    tokens.endDocument();
    return tokens.refusal();
}

std::vector<usize> edgesOfTokens(std::string_view text) {
    std::vector<usize> edges;
    bool inString = false;
    for (usize at = 0; at < text.size(); ++at) {
        const char character = text.at(at);
        if (inString && character == '\\') {
            ++at;
            continue;
        }
        if (character == '"') {
            inString = !inString;
        }
        if (!inString && kStructure.contains(character)) {
            if (edges.empty() || edges.back() != at) {
                edges.push_back(at);
            }
            if (at + 1 < text.size()) {
                edges.push_back(at + 1);
            }
        }
    }
    return edges;
}

std::optional<s64> integerOf(std::string_view written) {
    const std::vector<u8> bytes = bytesOf(R"({"n":)" + std::string(written) + "}");
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    return tokens.readInteger();
}

std::optional<s64> decimalOf(std::string_view written) {
    const std::vector<u8> bytes = bytesOf(R"({"n":)" + std::string(written) + "}");
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    return tokens.readDecimal();
}

std::string repeated(std::string_view text, usize count) {
    std::string out;
    for (usize turn = 0; turn < count; ++turn) {
        out += text;
    }
    return out;
}

} // namespace

TEST_CASE("a document is read front to back, each token with its value and its place",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(kEveryForm);
    const CheckedBytesProxy document(bytes);
    JsonTokenIterator tokens = JsonTokenIterator::overPackageText(document);
    const auto keyIs = [&](std::string_view key) {
        const std::optional<JsonText> read = tokens.nextKey();
        return read.has_value() && spells(JsonTextIterator(document, *read), key) &&
               tokens.place() + 1 == read->place;
    };
    REQUIRE(tokens.beginObject());
    CHECK(tokens.place() == 0);
    CHECK(keyIs("id"));
    CHECK(tokens.place() == 1);
    CHECK(tokens.readString() == JsonText{.place = 7, .length = 4, .characters = 3});
    CHECK(tokens.place() == 6);
    CHECK(keyIs("on"));
    CHECK(tokens.readBoolean() == true);
    CHECK(tokens.place() == kEveryForm.find("true"));
    CHECK(keyIs("off"));
    CHECK(tokens.readBoolean() == false);
    CHECK(keyIs("n"));
    CHECK(tokens.readInteger() == -12);
    CHECK(tokens.place() == kEveryForm.find("-12"));
    CHECK(keyIs("d"));
    CHECK(tokens.readDecimal() == 2'500);
    CHECK(keyIs("list"));
    REQUIRE(tokens.beginArray());
    CHECK(tokens.place() == kEveryForm.find("[1"));
    REQUIRE(tokens.nextElement());
    CHECK(tokens.place() == kEveryForm.find("1,["));
    CHECK(tokens.readInteger() == 1);
    REQUIRE(tokens.nextElement());
    CHECK(tokens.place() == kEveryForm.find("[]"));
    REQUIRE(tokens.beginArray());
    CHECK_FALSE(tokens.nextElement());
    CHECK(tokens.place() == kEveryForm.find("],{"));
    REQUIRE(tokens.nextElement());
    REQUIRE(tokens.beginObject());
    CHECK_FALSE(tokens.nextKey().has_value());
    CHECK(tokens.place() == kEveryForm.find("}]"));
    CHECK_FALSE(tokens.nextElement());
    CHECK(tokens.place() == kEveryForm.find("],\"in\""));
    CHECK(keyIs("in"));
    REQUIRE(tokens.beginObject());
    CHECK(keyIs("k"));
    CHECK(tokens.readString().has_value());
    CHECK_FALSE(tokens.nextKey().has_value());
    CHECK_FALSE(tokens.nextKey().has_value());
    CHECK(tokens.place() == kEveryForm.size() - 1);
    CHECK(tokens.endDocument());
    CHECK(tokens.refusal() == std::nullopt);
}

TEST_CASE("the smallest document is one empty object", "[addons][package]") {
    CHECK(refusalOfIntegers("{}") == std::nullopt);
    CHECK(refusalOfIntegers("") == fault(AddonCode::JsonTruncated, 0));
    CHECK(refusalOfIntegers("[]") == byteFault(AddonCode::JsonByte, 0, '['));
    CHECK(refusalOfIntegers("1") == byteFault(AddonCode::JsonByte, 0, '1'));
    CHECK(refusalOfIntegers("null") == byteFault(AddonCode::JsonByte, 0, 'n'));
    CHECK(refusalOfIntegers(" {}") == fault(AddonCode::JsonWhitespace, 0));
    CHECK(refusalOfIntegers("\xEF\xBB\xBF{}") == byteFault(AddonCode::JsonByte, 0, '\xEF'));
}

TEST_CASE("a document that is no object is refused whatever its reader asks for",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"("walk")");
    JsonTokenIterator tokens = tokensOf(bytes);
    CHECK(tokens.readString() == std::nullopt);
    CHECK(tokens.refusal() == byteFault(AddonCode::JsonByte, 0, '"'));
}

TEST_CASE("an object asked for as another type has no key to name", "[addons][package]") {
    const std::vector<u8> bytes = bytesOf("{}");
    JsonTokenIterator tokens = tokensOf(bytes);
    CHECK_FALSE(tokens.beginArray());
    CHECK(tokens.refusal() ==
          Refusal(
              PackageRefusal{.code = AddonCode::JsonType,
                             .place = 0,
                             .values = {RefusalValue{}, RefusalValue{.form = RefusalValueForm::Word,
                                                                     .word = AddonWord::Array}}}));
}

TEST_CASE("no space, tab or line end stands between two tokens", "[addons][package]") {
    REQUIRE(refusalOfEveryForm(kEveryForm) == std::nullopt);
    const std::vector<usize> edges = edgesOfTokens(kEveryForm);
    REQUIRE(edges.size() == 41);
    for (const usize edge : edges) {
        for (const char space : kWhiteSpace) {
            CAPTURE(edge, static_cast<int>(space));
            std::string text(kEveryForm);
            text.insert(edge, 1, space);
            CHECK(refusalOfEveryForm(text) == fault(AddonCode::JsonWhitespace, edge));
        }
    }
}

TEST_CASE("no other byte outside the grammar stands between two tokens", "[addons][package]") {
    constexpr std::string_view kStrange = "/#;'\x01\x0B\x1F\x7F\x80\xA0\xEF\xFF";
    for (const usize edge : edgesOfTokens(kEveryForm)) {
        for (const char byte : kStrange) {
            CAPTURE(edge, static_cast<int>(byte));
            std::string text(kEveryForm);
            text.insert(edge, 1, byte);
            CHECK(refusalOfEveryForm(text) == byteFault(AddonCode::JsonByte, edge, byte));
        }
    }
}

TEST_CASE("a comma, a colon or a bracket in the wrong place is refused where it stands",
          "[addons][package]") {
    using enum AddonCode;
    struct Row {
        std::string_view text;
        usize place;
    };
    constexpr std::array kObjects{
        Row{"{,}", 1},
        Row{R"({,"a":1})", 1},
        Row{R"({"a"})", 4},
        Row{R"({"a",1})", 4},
        Row{R"({"a"1})", 4},
        Row{R"({"a"::1})", 5},
        Row{R"({"a":})", 5},
        Row{R"({"a":,"b":1})", 5},
        Row{R"({"a":1,})", 7},
        Row{R"({"a":1,,"b":1})", 7},
        Row{R"({"a":1"b":1})", 6},
        Row{R"({"a":1])", 6},
        Row{R"({"a":1:1})", 6},
        Row{"{a:1}", 1},
        Row{"{1:1}", 1},
        Row{"{'a':1}", 1},
        Row{"{]", 1},
        Row{R"({"a":1/**/})", 6},
        Row{R"({"a":1//)", 6},
        Row{R"({"a":1true})", 6},
        Row{R"({"a":0x1})", 6},
    };
    for (const Row& row : kObjects) {
        CAPTURE(row.text);
        CHECK(refusalOfIntegers(row.text) ==
              byteFault(JsonByte, row.place, row.text.at(row.place)));
    }
    constexpr std::array kArrays{
        Row{"[,]", 1}, Row{"[,1]", 1},  Row{"[1,]", 3},      Row{"[1,,1]", 3}, Row{"[1}", 2},
        Row{"[}", 1},  Row{"[1:1]", 2}, Row{R"([1"a"])", 2}, Row{"[1[1]]", 2}, Row{"[:1]", 1},
    };
    for (const Row& row : kArrays) {
        CAPTURE(row.text);
        CHECK(refusalOfListMember(row.text) ==
              byteFault(JsonByte, kMemberPlace + row.place, row.text.at(row.place)));
    }
}

TEST_CASE("an element is known to begin with a value before its reader counts it",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"({"n":[1,]})");
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    tokens.beginArray();
    REQUIRE(tokens.nextElement());
    REQUIRE(tokens.readInteger() == 1);
    CHECK_FALSE(tokens.nextElement());
    CHECK(tokens.refusal() == byteFault(AddonCode::JsonByte, 8, ']'));
}

TEST_CASE("a string holds the bytes 20 to 7E and no other", "[addons][package]") {
    for (u32 value = 0; value <= std::numeric_limits<u8>::max(); ++value) {
        const char byte = static_cast<char>(value);
        if (byte == '"' || byte == '\\') {
            continue;
        }
        CAPTURE(value);
        const Refusal expected = value >= 0x20 && value <= 0x7E
                                     ? Refusal{}
                                     : byteFault(AddonCode::JsonByte, kMemberPlace + 2, byte);
        const std::string text = std::string("\"a") + byte + "\"";
        CHECK(refusalOfMember(text, AddonWord::String) == expected);
    }
}

TEST_CASE("a backslash stands before a quotation mark or a backslash only", "[addons][package]") {
    for (u32 value = 0; value <= std::numeric_limits<u8>::max(); ++value) {
        CAPTURE(value);
        const char byte = static_cast<char>(value);
        const Refusal expected = byte == '"' || byte == '\\'
                                     ? Refusal{}
                                     : byteFault(AddonCode::JsonEscape, kMemberPlace + 2, byte);
        const std::string text = std::string("\"\\") + byte + "\"";
        CHECK(refusalOfMember(text, AddonWord::String) == expected);
    }
}

TEST_CASE("a key is a string under the same rules", "[addons][package]") {
    using enum AddonCode;
    CHECK(refusalOfIntegers(R"({"":1})") == std::nullopt);
    CHECK(refusalOfIntegers(R"({"\"\\":1})") == std::nullopt);
    CHECK(refusalOfIntegers("{\"a\n\":1}") == byteFault(JsonByte, 3, '\n'));
    CHECK(refusalOfIntegers(R"({"\n":1})") == byteFault(JsonEscape, 3, 'n'));
    CHECK(refusalOfIntegers("{\"" + std::string(255, 'k') + "\":1}") == std::nullopt);
    CHECK(refusalOfIntegers("{\"" + std::string(256, 'k') + "\":1}") == fault(JsonString, 1));
}

TEST_CASE("a string has 255 characters at most, counted after the escapes are read",
          "[addons][package]") {
    using enum AddonCode;
    STATIC_REQUIRE(PackageLimits::kLongestJsonString == 255);
    const auto refusalOf = [](const std::string& written) {
        return refusalOfMember("\"" + written + "\"", AddonWord::String);
    };
    CHECK(refusalOf("") == std::nullopt);
    CHECK(refusalOf(std::string(255, 'a')) == std::nullopt);
    CHECK(refusalOf(std::string(256, 'a')) == fault(JsonString, kMemberPlace));
    CHECK(refusalOf(repeated(R"(\")", 255)) == std::nullopt);
    CHECK(refusalOf(repeated(R"(\\)", 256)) == fault(JsonString, kMemberPlace));
    CHECK(refusalOf(std::string(254, 'a') + R"(\")") == std::nullopt);
    CHECK(refusalOf(std::string(255, 'a') + R"(\")") == fault(JsonString, kMemberPlace));

    const std::vector<u8> bytes = bytesOf(R"({"n":")" + repeated(R"(\")", 255) + "\"}");
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    CHECK(tokens.readString() ==
          JsonText{.place = kMemberPlace + 1, .length = 510, .characters = 255});
}

TEST_CASE("the first fault inside a long string is the one that is told", "[addons][package]") {
    using enum AddonCode;
    const std::string full(255, 'a');
    CHECK(refusalOfMember("\"" + full + "\x01", AddonWord::String) ==
          byteFault(JsonByte, kMemberPlace + 256, '\x01'));
    CHECK(refusalOfMember("\"" + full + R"(\u)", AddonWord::String) ==
          byteFault(JsonEscape, kMemberPlace + 257, 'u'));
    CHECK(refusalOfMember("\"" + full + "a\x01", AddonWord::String) ==
          fault(JsonString, kMemberPlace));
}

TEST_CASE("an integer keeps its exact value up to ten digits", "[addons][package]") {
    CHECK(integerOf("0") == 0);
    CHECK(integerOf("7") == 7);
    CHECK(integerOf("10") == 10);
    CHECK(integerOf("-1") == -1);
    CHECK(integerOf("1234567890") == 1'234'567'890);
    CHECK(integerOf("9999999999") == 9'999'999'999);
    CHECK(integerOf("-9999999999") == -9'999'999'999);
}

TEST_CASE("a decimal is its value times 10,000, and a whole value may stand in its place",
          "[addons][package]") {
    STATIC_REQUIRE(PackageLimits::kDecimalScale == 10'000);
    CHECK(decimalOf("0.5") == 5'000);
    CHECK(decimalOf("-0.5") == -5'000);
    CHECK(decimalOf("1.05") == 10'500);
    CHECK(decimalOf("1.234") == 12'340);
    CHECK(decimalOf("0.0001") == 1);
    CHECK(decimalOf("-0.0001") == -1);
    CHECK(decimalOf("9999999999.9999") == 99'999'999'999'999);
    CHECK(decimalOf("-9999999999.9999") == -99'999'999'999'999);
    CHECK(decimalOf("0") == 0);
    CHECK(decimalOf("12") == 120'000);
    CHECK(decimalOf("-9999999999") == -99'999'999'990'000);
}

TEST_CASE("the first fault of a number is told whatever type its reader asked for",
          "[addons][package]") {
    using enum AddonWord;
    struct Row {
        std::string_view number;
        AddonWord reason;
    };
    constexpr std::array kRows{
        Row{"+1", Plus},
        Row{"+", Plus},
        Row{"+01", Plus},
        Row{"01", LeadingZero},
        Row{"00", LeadingZero},
        Row{"-01", LeadingZero},
        Row{"00.5", LeadingZero},
        Row{"00000000000", LeadingZero},
        Row{"12345678901", Digits},
        Row{"-12345678901", Digits},
        Row{"12345678901.5", Digits},
        Row{"1.", EmptyFraction},
        Row{"-0.", EmptyFraction},
        Row{"1.e2", EmptyFraction},
        Row{"1.-5", EmptyFraction},
        Row{"1.00001", FractionDigits},
        Row{"0.00000", FractionDigits},
        Row{"-0.00000", FractionDigits},
        Row{"1e2", Exponent},
        Row{"1E2", Exponent},
        Row{"0e0", Exponent},
        Row{"-0e1", Exponent},
        Row{"1.5e2", Exponent},
        Row{"1.50e2", Exponent},
        Row{"-0", NegativeZero},
        Row{"-0.0", NegativeZero},
        Row{"-0.0000", NegativeZero},
        Row{"1.50", TrailingZero},
        Row{"0.0", TrailingZero},
        Row{"12.0", TrailingZero},
        Row{"-1.5000", TrailingZero},
    };
    for (const Row& row : kRows) {
        for (const AddonWord asked : kForms) {
            CAPTURE(row.number, static_cast<int>(asked));
            CHECK(refusalOfMember(row.number, asked) == numberFault(kMemberPlace, row.reason));
        }
    }
}

TEST_CASE("a sign without a digit and a point without one before it are bytes out of place",
          "[addons][package]") {
    using enum AddonCode;
    CHECK(refusalOfMember("-", AddonWord::Integer) == byteFault(JsonByte, 6, '}'));
    CHECK(refusalOfMember("--1", AddonWord::Integer) == byteFault(JsonByte, 6, '-'));
    CHECK(refusalOfMember("-.5", AddonWord::Decimal) == byteFault(JsonByte, 6, '.'));
    CHECK(refusalOfMember("- 1", AddonWord::Integer) == byteFault(JsonByte, 6, ' '));
    CHECK(refusalOfMember("-Infinity", AddonWord::Decimal) == byteFault(JsonByte, 6, 'I'));
    CHECK(refusalOfMember(".5", AddonWord::Decimal) == byteFault(JsonByte, 5, '.'));
    CHECK(refusalOfMember("1.5.5", AddonWord::Decimal) == byteFault(JsonByte, 8, '.'));
}

TEST_CASE("there is no bare word but true and false", "[addons][package]") {
    using enum AddonCode;
    constexpr std::array<std::string_view, 12> kWords{"null",   "True",  "TRUE",      "tru",
                                                      "truE",   "trues", "truefalse", "fals",
                                                      "falsey", "NaN",   "Infinity",  "t"};
    for (const std::string_view word : kWords) {
        for (const AddonWord asked : kForms) {
            CAPTURE(word, static_cast<int>(asked));
            CHECK(refusalOfMember(word, asked) == fault(JsonLiteral, kMemberPlace));
        }
    }
    CHECK(refusalOfMember("true1", AddonWord::Boolean) == byteFault(JsonByte, 9, '1'));
}

TEST_CASE("a value is told apart from the type asked for by its first byte", "[addons][package]") {
    struct Row {
        std::string_view value;
        AddonWord form;
    };
    constexpr std::array kRows{
        Row{"{}", AddonWord::Object},     Row{"[]", AddonWord::Array},
        Row{R"("1")", AddonWord::String}, Row{"1", AddonWord::Integer},
        Row{"1.5", AddonWord::Decimal},   Row{"true", AddonWord::Boolean},
        Row{"false", AddonWord::Boolean},
    };
    for (const Row& row : kRows) {
        for (const AddonWord asked : kForms) {
            CAPTURE(row.value, static_cast<int>(asked));
            const bool fits = asked == row.form ||
                              (asked == AddonWord::Decimal && row.form == AddonWord::Integer);
            CHECK(refusalOfMember(row.value, asked) ==
                  (fits ? Refusal{} : typeFault(kMemberPlace, "n", asked)));
        }
    }
    CHECK(refusalOfMember("\"\x01\\u", AddonWord::Integer) ==
          typeFault(kMemberPlace, "n", AddonWord::Integer));
    CHECK(refusalOfMember("[,", AddonWord::Object) ==
          typeFault(kMemberPlace, "n", AddonWord::Object));
}

TEST_CASE("a value of the wrong type names the key that it stands under", "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"({"a":[[1],{"b":1},2]})");
    const auto entered = [&bytes] {
        JsonTokenIterator tokens = tokensOf(bytes);
        tokens.beginObject();
        tokens.nextKey();
        tokens.beginArray();
        tokens.nextElement();
        return tokens;
    };
    JsonTokenIterator element = entered();
    CHECK_FALSE(element.beginObject());
    CHECK(element.refusal() == typeFault(6, "a", AddonWord::Object));

    JsonTokenIterator inner = entered();
    inner.beginArray();
    inner.nextElement();
    CHECK(inner.readBoolean() == std::nullopt);
    CHECK(inner.refusal() == typeFault(7, "a", AddonWord::Boolean));

    JsonTokenIterator deeper = entered();
    deeper.beginArray();
    deeper.nextElement();
    deeper.readInteger();
    deeper.nextElement();
    deeper.nextElement();
    deeper.beginObject();
    deeper.nextKey();
    JsonTokenIterator after = deeper;
    CHECK(deeper.readString() == std::nullopt);
    CHECK(deeper.refusal() == typeFault(15, "b", AddonWord::String));

    after.readInteger();
    after.nextKey();
    after.nextElement();
    CHECK_FALSE(after.beginObject());
    CHECK(after.refusal() == typeFault(18, "a", AddonWord::Object));
}

TEST_CASE("the key in a refusal is quoted as text of a package", "[addons][package]") {
    const auto refusalUnder = [](const std::string& key) {
        const std::vector<u8> bytes = bytesOf("{\"" + key + "\":true}");
        JsonTokenIterator tokens = tokensOf(bytes);
        tokens.beginObject();
        tokens.nextKey();
        tokens.readInteger();
        return tokens.refusal();
    };
    CHECK(refusalUnder(R"(a\"B)") == typeFault(8, "a%22%42", AddonWord::Integer));
    CHECK(refusalUnder("") == typeFault(4, "", AddonWord::Integer));
    CHECK(refusalUnder(std::string(33, 'k')) ==
          typeFault(37, std::string(32, 'k'), AddonWord::Integer));
}

TEST_CASE("objects and arrays stand eight deep and no deeper", "[addons][package]") {
    STATIC_REQUIRE(PackageLimits::kDeepestJson == 8);
    const std::vector<u8> lists = bytesOf(R"({"n":[[[[[[[1],[]]]]]]]})");
    JsonTokenIterator tokens = tokensOf(lists);
    REQUIRE(tokens.beginObject());
    REQUIRE(tokens.nextKey().has_value());
    for (usize depth = 2; depth <= 8; ++depth) {
        CAPTURE(depth);
        REQUIRE(tokens.beginArray());
        REQUIRE(tokens.nextElement());
    }
    CHECK(tokens.readInteger() == 1);
    CHECK_FALSE(tokens.nextElement());
    REQUIRE(tokens.nextElement());
    REQUIRE(tokens.beginArray());
    for (usize depth = 8; depth >= 2; --depth) {
        CHECK_FALSE(tokens.nextElement());
    }
    CHECK_FALSE(tokens.nextKey().has_value());
    CHECK(tokens.endDocument());

    const std::vector<u8> bytes = bytesOf(repeated(R"({"n":)", 8) + "{}");
    const std::vector<u8> mixed = bytesOf(repeated(R"({"n":)", 8) + "[]");
    for (const bool array : {false, true}) {
        CAPTURE(array);
        JsonTokenIterator objects = tokensOf(array ? mixed : bytes);
        for (usize depth = 1; depth <= 8; ++depth) {
            REQUIRE(objects.beginObject());
            REQUIRE(objects.nextKey().has_value());
        }
        const bool entered = array ? objects.beginArray() : objects.beginObject();
        CHECK_FALSE(entered);
        CHECK(objects.refusal() == fault(AddonCode::JsonDepth, 40));
    }
}

TEST_CASE("a text that ends inside its document is refused one past its last byte",
          "[addons][package]") {
    for (usize length = 0; length < kEveryForm.size(); ++length) {
        CAPTURE(length);
        CHECK(refusalOfEveryForm(kEveryForm.substr(0, length)) ==
              fault(AddonCode::JsonTruncated, length));
    }
}

TEST_CASE("a number or a word that the end of the text cuts is no value yet", "[addons][package]") {
    using enum AddonCode;
    struct Row {
        std::string_view text;
        AddonCode code;
        usize place;
    };
    constexpr std::array kRows{
        Row{R"({"n":12)", JsonTruncated, 7},  Row{R"({"n":-0)", JsonTruncated, 7},
        Row{R"({"n":1.)", JsonTruncated, 7},  Row{R"({"n":1.50)", JsonTruncated, 9},
        Row{R"({"n":tru)", JsonTruncated, 8}, Row{R"({"n":false)", JsonTruncated, 10},
        Row{R"({"n":nul)", JsonLiteral, 5},   Row{R"({"n":trues)", JsonLiteral, 5},
    };
    for (const Row& row : kRows) {
        CAPTURE(row.text);
        CHECK(refusalOfIntegers(row.text) == fault(row.code, row.place));
    }
    CHECK(refusalOfIntegers(R"({"n":01)") == numberFault(5, AddonWord::LeadingZero));

    const std::vector<u8> number = bytesOf(R"({"n":12)");
    JsonTokenIterator cutNumber = tokensOf(number);
    cutNumber.beginObject();
    cutNumber.nextKey();
    CHECK(cutNumber.readInteger() == std::nullopt);

    const std::vector<u8> word = bytesOf(R"({"n":true)");
    JsonTokenIterator cutWord = tokensOf(word);
    cutWord.beginObject();
    cutWord.nextKey();
    CHECK(cutWord.readBoolean() == std::nullopt);
}

TEST_CASE("nothing follows the closing brace of a document", "[addons][package]") {
    constexpr std::array<std::string_view, 6> kAfter{"\n", " ", "{}", "}", ",", "\x80"};
    for (const std::string_view after : kAfter) {
        CAPTURE(after);
        CHECK(refusalOfEveryForm(std::string(kEveryForm) + std::string(after)) ==
              fault(AddonCode::JsonTrailing, kEveryForm.size()));
    }
}

TEST_CASE("a reader gives nothing more after its first refusal", "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"({"a":null,"b":[1],"c":{"d":true}})");
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    CHECK(tokens.readString() == std::nullopt);
    const Refusal first = tokens.refusal();
    const usize place = tokens.place();
    REQUIRE(first == fault(AddonCode::JsonLiteral, 5));
    for (usize turn = 0; turn < 3; ++turn) {
        CHECK_FALSE(tokens.beginObject());
        CHECK(tokens.nextKey() == std::nullopt);
        CHECK_FALSE(tokens.beginArray());
        CHECK_FALSE(tokens.nextElement());
        CHECK(tokens.readString() == std::nullopt);
        CHECK(tokens.readInteger() == std::nullopt);
        CHECK(tokens.readDecimal() == std::nullopt);
        CHECK(tokens.readBoolean() == std::nullopt);
        CHECK_FALSE(tokens.endDocument());
        CHECK(tokens.refusal() == first);
        CHECK(tokens.place() == place);
    }
}

TEST_CASE("a question out of turn is a fault of the reader's user and not of the package",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"({"a":[1,2],"b":1})");
    JsonTokenIterator tokens = tokensOf(bytes);
    CHECK_THROWS_AS(tokens.nextKey(), CheckedAccessError);
    CHECK_THROWS_AS(tokens.nextElement(), CheckedAccessError);
    CHECK_THROWS_AS(tokens.endDocument(), CheckedAccessError);
    REQUIRE(tokens.beginObject());
    CHECK_THROWS_AS(tokens.readString(), CheckedAccessError);
    CHECK_THROWS_AS(tokens.beginObject(), CheckedAccessError);
    CHECK_THROWS_AS(tokens.nextElement(), CheckedAccessError);
    CHECK_THROWS_AS(tokens.endDocument(), CheckedAccessError);
    REQUIRE(tokens.nextKey().has_value());
    CHECK_THROWS_AS(tokens.nextKey(), CheckedAccessError);
    REQUIRE(tokens.beginArray());
    CHECK_THROWS_AS(tokens.nextKey(), CheckedAccessError);
    CHECK_THROWS_AS(tokens.readInteger(), CheckedAccessError);
    REQUIRE(tokens.nextElement());
    CHECK_THROWS_AS(tokens.nextElement(), CheckedAccessError);
    CHECK(tokens.readInteger() == 1);
    REQUIRE(tokens.nextElement());
    CHECK(tokens.readInteger() == 2);
    CHECK_FALSE(tokens.nextElement());
    REQUIRE(tokens.nextKey().has_value());
    CHECK(tokens.readInteger() == 1);
    CHECK_FALSE(tokens.nextKey().has_value());
    CHECK_THROWS_AS(tokens.nextKey(), CheckedAccessError);
    CHECK_THROWS_AS(tokens.nextElement(), CheckedAccessError);
    CHECK_THROWS_AS(tokens.readInteger(), CheckedAccessError);
    CHECK(tokens.endDocument());
}

TEST_CASE("a text above the limit of a definition never reaches the reader", "[addons][package]") {
    std::vector<u8> bytes(PackageLimits::kMostDefinitionBytes, u8{'{'});
    CHECK_NOTHROW(tokensOf(bytes));
    bytes.push_back(u8{'{'});
    CHECK_THROWS_AS(tokensOf(bytes), CheckedAccessError);
}

TEST_CASE("a document is read without asking for memory", "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(kEveryForm);
    test::AllocationLedgerObserver reading;
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    const std::optional<JsonText> text = tokens.readString();
    tokens.nextKey();
    const std::optional<bool> on = tokens.readBoolean();
    tokens.nextKey();
    const std::optional<bool> off = tokens.readBoolean();
    tokens.nextKey();
    const std::optional<s64> number = tokens.readInteger();
    const test::AllocationAccount account = reading.finish();
    CHECK(text.has_value());
    CHECK(on == true);
    CHECK(off == false);
    CHECK(number == -12);
    CHECK(account.requests == 0);
}

TEST_CASE("an author may write white space between any two tokens and inside none",
          "[addons][package]") {
    std::string spaced;
    bool inString = false;
    for (const char character : kEveryForm) {
        inString = inString != (character == '"' && !spaced.ends_with('\\'));
        const bool isStructure = !inString && kStructure.contains(character);
        spaced +=
            isStructure ? " \t" + std::string(1, character) + "\r\n" : std::string(1, character);
    }
    CHECK(refusalOfSource(spaced) == std::nullopt);
    CHECK(refusalOfSource(R"({"n":1 2})") == byteFault(AddonCode::JsonByte, 7, '2'));
    CHECK(refusalOfSource(R"({"n":- 1})") == byteFault(AddonCode::JsonByte, 6, ' '));
    CHECK(refusalOfSource(R"({"n":tr ue})") == fault(AddonCode::JsonLiteral, 5));
    CHECK(refusalOfSource("{\"n\":\"a\tb\"}") == byteFault(AddonCode::JsonByte, 7, '\t'));
    CHECK(refusalOfSource("{\f}") == byteFault(AddonCode::JsonByte, 1, '\f'));
    CHECK(refusalOfSource("{} {}") == fault(AddonCode::JsonTrailing, 3));
    CHECK(refusalOfSource(R"({"n":1 ,})") == byteFault(AddonCode::JsonByte, 8, '}'));
    CHECK(refusalOfSource("{ ") == fault(AddonCode::JsonTruncated, 2));
}

TEST_CASE("an author may end a fraction in zeros and keeps every other rule of numbers",
          "[addons][package]") {
    const auto decimalOf = [](std::string_view number) {
        const std::vector<u8> bytes = bytesOf(R"({"n": )" + std::string(number) + "}");
        JsonTokenIterator tokens = sourceTokensOf(bytes);
        tokens.beginObject();
        tokens.nextKey();
        return tokens.readDecimal();
    };
    CHECK(decimalOf("12.0") == 120'000);
    CHECK(decimalOf("1.50") == 15'000);
    CHECK(decimalOf("-0.2500") == -2'500);
    const std::vector<u8> whole = bytesOf(R"({"n":12.0})");
    JsonTokenIterator tokens = sourceTokensOf(whole);
    tokens.beginObject();
    tokens.nextKey();
    CHECK(tokens.readInteger() == std::nullopt);
    CHECK(tokens.refusal() == typeFault(5, "n", AddonWord::Integer));
    for (const auto& [number, reason] :
         {std::pair{"-0", AddonWord::NegativeZero}, std::pair{"-0.0", AddonWord::NegativeZero},
          std::pair{"1e2", AddonWord::Exponent}, std::pair{"01", AddonWord::LeadingZero},
          std::pair{"1.", AddonWord::EmptyFraction},
          std::pair{"1.00000", AddonWord::FractionDigits}}) {
        CHECK(refusalOfSource(R"({"n":)" + std::string(number) + "}") == numberFault(5, reason));
    }
}

TEST_CASE("a value is passed over whole, or its first fault is told", "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"({"a":{"b":[1,{"c":"x"},[]],"d":true},"e":2})");
    JsonTokenIterator tokens = tokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    CHECK(tokens.passValue());
    CHECK(tokens.nextKey().has_value());
    CHECK(tokens.readInteger() == 2);
    CHECK_FALSE(tokens.nextKey().has_value());
    CHECK(tokens.endDocument());
    CHECK_THROWS_AS(tokens.passValue(), CheckedAccessError);
    CHECK(refusalOfSource(R"({"a":{"b":[1,{"c":"x" "y"}]}})") ==
          byteFault(AddonCode::JsonByte, 22, '"'));
    CHECK(refusalOfSource(R"({"a":[[[[[[[0]]]]]]]})") == std::nullopt);
    CHECK(refusalOfSource(R"({"a":[[[[[[[[0]]]]]]]]})") == fault(AddonCode::JsonDepth, 12));
}

TEST_CASE("the strings of a value are found at every depth and its keys are not",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"({"a":[ "1", {"k":"2"}, 3, ["4"]],"b":"5"})");
    JsonTokenIterator tokens = sourceTokensOf(bytes);
    tokens.beginObject();
    tokens.nextKey();
    std::string found;
    while (const std::optional<JsonText> string = tokens.nextString(1)) {
        appendCharacters(found, JsonTextIterator(CheckedBytesProxy(bytes), *string));
    }
    CHECK(found == "124");
    CHECK(tokens.nextKey().has_value());
}

TEST_CASE("a reader returns to a bookmark and forgets what it refused after it",
          "[addons][package]") {
    const std::vector<u8> bytes = bytesOf(R"({"a":[1,"x"],"b":{ },"c":[ ]})");
    JsonTokenIterator tokens = sourceTokensOf(bytes);
    const JsonBookmark start = tokens.bookmark();
    tokens.beginObject();
    tokens.nextKey();
    const JsonBookmark value = tokens.bookmark();
    CHECK(value.place == 1);
    CHECK_FALSE(tokens.holdsNothing(AddonWord::Array));
    CHECK_FALSE(tokens.holdsNothing(AddonWord::Object));
    CHECK(tokens.bookmark() == value);
    CHECK(tokens.readBoolean() == std::nullopt);
    REQUIRE(tokens.refusal().has_value());
    tokens.returnTo(value);
    CHECK(tokens.refusal() == std::nullopt);
    CHECK(tokens.passValue());
    tokens.nextKey();
    CHECK(tokens.holdsNothing(AddonWord::Object));
    CHECK_FALSE(tokens.holdsNothing(AddonWord::Array));
    tokens.passValue();
    tokens.nextKey();
    CHECK(tokens.holdsNothing(AddonWord::Array));
    tokens.returnTo(start);
    CHECK(tokens.passValue());
    CHECK(tokens.endDocument());
}

TEST_CASE("an author's text has the limit of a definition's source", "[addons][package]") {
    const std::vector<u8> bytes(PackageLimits::kMostDefinitionSourceBytes + 1, ' ');
    const CheckedBytesProxy text(bytes);
    CHECK_THROWS_AS(JsonTokenIterator::overSourceText(text), CheckedAccessError);
    CHECK(JsonTokenIterator::overSourceText(text.slice(0, text.size() - 1)).refusal() ==
          std::nullopt);
}
