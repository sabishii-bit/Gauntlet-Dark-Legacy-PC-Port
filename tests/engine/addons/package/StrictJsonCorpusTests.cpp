#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/CanonicalCopyVisitor.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

using test::CanonicalCopyVisitor;
using test::SpecimenForm;
using test::SpecimenValue;

constexpr std::string_view kEveningWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":1,"max":4,"default":2}]})";

constexpr usize kMostBytesOfARefusal = 4'096;
constexpr std::string_view kAuthor = R"("author":"Sample Author",)";
constexpr std::string_view kSummary = R"("summary":"A few walkers after two minutes.",)";

constexpr JsonKeyRow required(std::string_view key) {
    return JsonKeyRow{.key = key, .required = true};
}

constexpr JsonKeyRow optional(std::string_view key) {
    return JsonKeyRow{.key = key};
}

constexpr JsonKeyRow absentWhenEmpty(std::string_view key) {
    return JsonKeyRow{.key = key, .emptyMark = EmptyMark::MeansAbsent};
}

SpecimenValue listOf(SpecimenValue item) {
    return SpecimenValue::holding(SpecimenForm::List, std::move(item));
}

SpecimenValue manifestShape() {
    const SpecimenValue text = SpecimenValue::of(SpecimenForm::String);
    const SpecimenValue integer = SpecimenValue::of(SpecimenForm::Integer);
    const SpecimenValue words = SpecimenValue::holding(SpecimenForm::Set, text);
    const SpecimenValue entry = SpecimenValue::withMembers(
        {{required("kind"), text}, {required("name"), text}, {required("list"), text}},
        AddonWord::Provides);
    const SpecimenValue lent = SpecimenValue::withMembers(
        {{required("name"), text}, {required("kind"), text}, {required("ref"), text}},
        AddonWord::Palette);
    const SpecimenValue setting = SpecimenValue::withMembers({{required("name"), text},
                                                              {required("scope"), text},
                                                              {required("type"), text},
                                                              {optional("label"), text},
                                                              {optional("min"), integer},
                                                              {optional("max"), integer},
                                                              {required("default"), integer}},
                                                             AddonWord::Settings);
    return SpecimenValue::withMembers({{required("format"), integer},
                                       {required("id"), text},
                                       {required("version"), listOf(integer)},
                                       {required("api"), integer},
                                       {optional("draft"), integer},
                                       {required("title"), text},
                                       {optional("author"), text},
                                       {optional("summary"), text},
                                       {optional("license"), text},
                                       {absentWhenEmpty("expansions"), words},
                                       {required("uses"), words},
                                       {required("provides"), listOf(entry)},
                                       {absentWhenEmpty("palette"), listOf(lent)},
                                       {absentWhenEmpty("settings"), listOf(setting)}});
}

struct JsonVector {
    std::string_view name;
    std::string manifest;
    AddonCode code = AddonCode::End;
    usize place = 0;
    std::array<RefusalValue, kMostRefusalValues> values{};
};

std::string with(std::string_view sound, std::string_view hostile) {
    std::string manifest(kEveningWalk);
    manifest.replace(manifest.find(sound), sound.size(), hostile);
    return manifest;
}

std::string withVersion(std::string_view number) {
    return with("[1,0,0]", "[" + std::string(number) + ",0,0]");
}

std::string withSummaryBeforeAuthor() {
    std::string manifest = with(kAuthor, "");
    manifest.insert(manifest.find(kSummary) + kSummary.size(), kAuthor);
    return manifest;
}

std::string withExpansions(std::string_view list) {
    return with(R"("uses":)", R"("expansions":)" + std::string(list) + R"(,"uses":)");
}

std::array<RefusalValue, kMostRefusalValues> keyValue(std::string_view key) {
    return {RefusalValue::ofText(key)};
}

std::array<RefusalValue, kMostRefusalValues> byteValue(u8 byte) {
    return {RefusalValue{.form = RefusalValueForm::Integer, .integer = byte}};
}

std::array<RefusalValue, kMostRefusalValues> wordValue(AddonWord word) {
    return {RefusalValue{.form = RefusalValueForm::Word, .word = word}};
}

std::array<RefusalValue, kMostRefusalValues> typeValues(std::string_view key, AddonWord expected) {
    return {RefusalValue{.form = RefusalValueForm::Text, .text = std::string(key)},
            RefusalValue{.form = RefusalValueForm::Word, .word = expected}};
}

std::vector<JsonVector> jsonVectors() {
    using enum AddonCode;
    const std::string sound(kEveningWalk);
    return {
        {"json/bom", "\xEF\xBB\xBF" + sound, JsonByte, 0, byteValue(0xEF)},
        {"json/comment", with("{", "{/*1*/"), JsonByte, 1, byteValue('/')},
        {"json/whitespace", with("{", "{ "), JsonWhitespace, 1},
        {"json/trailing-newline", sound + "\n", JsonTrailing, 447},
        {"json/trailing-object", sound + "{}", JsonTrailing, 447},
        {"json/null", with(R"("Sample Author")", "null"), JsonLiteral, 100},
        {"json/exponent", withVersion("1e2"), JsonNumber, 43, wordValue(AddonWord::Exponent)},
        {"json/leading-zero", withVersion("01"), JsonNumber, 43, wordValue(AddonWord::LeadingZero)},
        {"json/plus-sign", withVersion("+1"), JsonNumber, 43, wordValue(AddonWord::Plus)},
        {"json/negative-zero", withVersion("-0"), JsonNumber, 43,
         wordValue(AddonWord::NegativeZero)},
        {"json/negative-zero-fraction", withVersion("-0.0"), JsonNumber, 43,
         wordValue(AddonWord::NegativeZero)},
        {"json/eleven-digits", withVersion("12345678901"), JsonNumber, 43,
         wordValue(AddonWord::Digits)},
        {"json/five-fraction-digits", withVersion("1.00001"), JsonNumber, 43,
         wordValue(AddonWord::FractionDigits)},
        {"json/empty-fraction", withVersion("1."), JsonNumber, 43,
         wordValue(AddonWord::EmptyFraction)},
        {"json/trailing-zero", withVersion("1.50"), JsonNumber, 43,
         wordValue(AddonWord::TrailingZero)},
        {"json/decimal-in-integer-field", with(R"("api":1)", R"("api":1.5)"), JsonType, 56,
         typeValues("api", AddonWord::Integer)},
        {"json/unicode-escape", with("Evening Walk", R"(Evening\u0020Walk)"), JsonEscape, 85,
         byteValue('u')},
        {"json/control-character", with("Evening Walk", "Evening\nWalk"), JsonByte, 84,
         byteValue('\n')},
        {"json/non-ascii", with("Evening Walk", "Evening\xC3\xA9"), JsonByte, 84, byteValue(0xC3)},
        {"json/string-256", with("A few walkers after two minutes.", std::string(256, 'a')),
         JsonString, 126},
        {"json/truncated", sound.substr(0, 80), JsonTruncated, 80},
        {"json/nesting-bomb", with(R"("evening-walk")", std::string(10'000, '[')), JsonType, 17,
         typeValues("id", AddonWord::String)},
        {"json/wrong-type", with(R"("api":1)", R"("api":"1")"), JsonType, 56,
         typeValues("api", AddonWord::Integer)},
        {"json/duplicate-key", with(R"("version")", R"("id":"evening-walk","version")"),
         JsonDuplicateKey, 32, keyValue("id")},
        {"json/key-order", withSummaryBeforeAuthor(), JsonKeyOrder, 136, keyValue("author")},
        {"json/set-unsorted", withExpansions(R"(["n64","dc"])"), JsonSetOrder, 201},
        {"json/empty-optional", withExpansions("[]"), JsonEmptyOptional, 194,
         keyValue("expansions")},
    };
}

} // namespace

TEST_CASE("the manifest that the hostile texts are made from is read and written back unchanged",
          "[addons][package]") {
    const test::HostilePackage package =
        test::HostilePackageBuilder().part("addon.json", kEveningWalk).build();
    const test::HostilePackageRecord& record = package.records.at(0);
    CanonicalCopyVisitor visitor(
        CheckedBytesProxy(package.bytes).slice(record.bodyOffset, record.bodyBytes));
    CHECK(kEveningWalk.size() == 447);
    CHECK(visitor.visit(manifestShape()) == std::nullopt);
    CHECK(visitor.members() == 26);
    CHECK(visitor.copy() == kEveningWalk);
}

TEST_CASE("each hostile text of the strict JSON is refused with its code and its place",
          "[addons][package]") {
    const std::vector<JsonVector> vectors = jsonVectors();
    const SpecimenValue shape = manifestShape();
    REQUIRE(vectors.size() == 27);
    for (const JsonVector& hostile : vectors) {
        CAPTURE(hostile.name);
        const test::HostilePackage package = test::HostilePackageBuilder()
                                                 .part("addon.json", hostile.manifest)
                                                 .part("shared/stages.json", R"({"format":1})")
                                                 .build();
        const test::HostilePackageRecord& record = package.records.at(0);
        const CheckedBytesProxy manifest =
            CheckedBytesProxy(package.bytes).slice(record.bodyOffset, record.bodyBytes);

        test::AllocationLedgerObserver ledger;
        const std::optional<PackageRefusal> refusal = CanonicalCopyVisitor(manifest).visit(shape);
        const test::AllocationAccount account = ledger.finish();

        CHECK(refusal == PackageRefusal{.code = hostile.code,
                                        .place = hostile.place,
                                        .values = hostile.values});
        CHECK(CanonicalCopyVisitor(manifest).visit(shape) == refusal);
        CHECK(account.totalRequested <= kMostBytesOfARefusal);
    }
}
