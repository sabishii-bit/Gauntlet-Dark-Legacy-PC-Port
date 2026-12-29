#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/CanonicalCopyVisitor.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PartIndexBuilder.h"
#include "engine/addons/package/RefusalCorpusFactory.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/addons/package/ToldRefusalAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

using test::CanonicalCopyVisitor;
using test::RefusalDetail;
using test::RefusalVector;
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

std::vector<u8> packageWith(std::string_view manifest) {
    return test::HostilePackageBuilder()
        .part("addon.json", manifest)
        .part("shared/stages.json", R"({"format":1})")
        .build()
        .bytes;
}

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

RefusalVector vectorOf(std::string_view name, std::string manifest, AddonCode code,
                       RefusalDetail detail) {
    return RefusalVector{
        .name = std::string(name),
        .build = [text = std::move(manifest)] { return packageWith(text); },
        .code = code,
        .detail = std::move(detail),
    };
}

RefusalVector numberVector(std::string_view name, std::string_view number, AddonWord reason) {
    RefusalVector vector = vectorOf(name, withVersion(number), AddonCode::JsonNumber,
                                    {.place = 43, .values = wordValue(reason)});
    vector.word = reason;
    return vector;
}

std::vector<RefusalVector> jsonVectors() {
    using enum AddonCode;
    const std::string sound(kEveningWalk);
    return {
        vectorOf("json/bom", "\xEF\xBB\xBF" + sound, JsonByte,
                 {.place = 0, .values = byteValue(0xEF)}),
        vectorOf("json/comment", with("{", "{/*1*/"), JsonByte,
                 {.place = 1, .values = byteValue('/')}),
        vectorOf("json/whitespace", with("{", "{ "), JsonWhitespace, {.place = 1}),
        vectorOf("json/trailing-newline", sound + "\n", JsonTrailing, {.place = 447}),
        vectorOf("json/trailing-object", sound + "{}", JsonTrailing, {.place = 447}),
        vectorOf("json/null", with(R"("Sample Author")", "null"), JsonLiteral, {.place = 100}),
        numberVector("json/exponent", "1e2", AddonWord::Exponent),
        numberVector("json/leading-zero", "01", AddonWord::LeadingZero),
        numberVector("json/plus-sign", "+1", AddonWord::Plus),
        numberVector("json/negative-zero", "-0", AddonWord::NegativeZero),
        numberVector("json/negative-zero-fraction", "-0.0", AddonWord::NegativeZero),
        numberVector("json/eleven-digits", "12345678901", AddonWord::Digits),
        numberVector("json/five-fraction-digits", "1.00001", AddonWord::FractionDigits),
        numberVector("json/empty-fraction", "1.", AddonWord::EmptyFraction),
        numberVector("json/trailing-zero", "1.50", AddonWord::TrailingZero),
        vectorOf("json/decimal-in-integer-field", with(R"("api":1)", R"("api":1.5)"), JsonType,
                 {.place = 56, .values = typeValues("api", AddonWord::Integer)}),
        vectorOf("json/unicode-escape", with("Evening Walk", R"(Evening\u0020Walk)"), JsonEscape,
                 {.place = 85, .values = byteValue('u')}),
        vectorOf("json/control-character", with("Evening Walk", "Evening\nWalk"), JsonByte,
                 {.place = 84, .values = byteValue('\n')}),
        vectorOf("json/non-ascii", with("Evening Walk", "Evening\xC3\xA9"), JsonByte,
                 {.place = 84, .values = byteValue(0xC3)}),
        vectorOf("json/string-256", with("A few walkers after two minutes.", std::string(256, 'a')),
                 JsonString, {.place = 126}),
        vectorOf("json/truncated", sound.substr(0, 80), JsonTruncated, {.place = 80}),
        vectorOf("json/nesting-bomb", with(R"("evening-walk")", std::string(10'000, '[')), JsonType,
                 {.place = 17, .values = typeValues("id", AddonWord::String)}),
        vectorOf("json/wrong-type", with(R"("api":1)", R"("api":"1")"), JsonType,
                 {.place = 56, .values = typeValues("api", AddonWord::Integer)}),
        vectorOf("json/duplicate-key", with(R"("version")", R"("id":"evening-walk","version")"),
                 JsonDuplicateKey, {.place = 32, .values = keyValue("id")}),
        vectorOf("json/key-order", withSummaryBeforeAuthor(), JsonKeyOrder,
                 {.place = 136, .values = keyValue("author")}),
        vectorOf("json/set-unsorted", withExpansions(R"(["n64","dc"])"), JsonSetOrder,
                 {.place = 201}),
        vectorOf("json/empty-optional", withExpansions("[]"), JsonEmptyOptional,
                 {.place = 194, .values = keyValue("expansions")}),
    };
}

std::vector<std::string> refusalsOfSource(std::string_view manifest) {
    const std::vector<u8> bytes(manifest.begin(), manifest.end());
    CanonicalCopyVisitor visitor = CanonicalCopyVisitor::overSourceText(CheckedBytesProxy(bytes));
    visitor.visit(manifestShape());
    return test::ToldRefusalAdapter::told(visitor.takeFindings().refusals);
}

std::string manifestOf(const RefusalVector& vector) {
    const std::vector<u8> package = vector.build();
    const CheckedBytesProxy view(package);
    PackageHeader header;
    PackagePartTable table;
    REQUIRE_FALSE(PackageHeaderBuilder(package.size(), package.size()).build(view, header));
    REQUIRE_FALSE(PartIndexBuilder(package.size(), header).build(view, table));
    const PackagePart& manifest = table.parts.at(0);
    const auto body = std::span(package).subspan(manifest.place, manifest.bytes);
    return {body.begin(), body.end()};
}

std::vector<std::string> none() {
    return {};
}

} // namespace

std::vector<RefusalVector> test::strictJsonCorpus() {
    return jsonVectors();
}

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
          "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor(
        [](std::span<const u8> bytes, const RefusalVector& vector) {
            return test::BuiltManifestFacade::answerTo(bytes, vector);
        });
    const std::vector<RefusalVector> vectors = jsonVectors();
    CHECK(vectors.size() == 27);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("an author's layout frees the spacing, the orders and the last zero, and nothing else",
          "[addons][package][corpus]") {
    const std::array<std::string_view, 5> free{"json/whitespace", "json/trailing-newline",
                                               "json/key-order", "json/set-unsorted",
                                               "json/empty-optional"};
    for (const RefusalVector& vector : jsonVectors()) {
        CAPTURE(vector.name);
        const std::vector<std::string> told = refusalsOfSource(manifestOf(vector));
        if (std::ranges::contains(free, vector.name)) {
            CHECK(told == none());
        } else if (vector.name == "json/nesting-bomb") {
            CHECK(told == std::vector<std::string>{"json.depth@24"});
        } else if (vector.name == "json/trailing-zero") {
            CHECK(told == std::vector<std::string>{"json.type@43 'version' integer"});
        } else {
            CHECK(told == std::vector{test::ToldRefusalAdapter::told(PackageRefusal{
                              .code = vector.code,
                              .place = vector.detail.value_or(test::RefusalDetail{}).place,
                              .values = vector.detail.value_or(test::RefusalDetail{}).values})});
        }
    }
}

TEST_CASE("an author's text in any layout has one canonical text", "[addons][package]") {
    const std::vector<std::string> layouts{
        std::string(kEveningWalk), "\r\n" + withSummaryBeforeAuthor() + " \t\r\n",
        with(R"("api":1,"draft":1)", "\"draft\" : 1 ,\n\t\"api\" :1"), withExpansions("[ ]")};
    for (const std::string& layout : layouts) {
        const std::vector<u8> bytes(layout.begin(), layout.end());
        CanonicalCopyVisitor visitor =
            CanonicalCopyVisitor::overSourceText(CheckedBytesProxy(bytes));
        CHECK(visitor.visit(manifestShape()) == std::nullopt);
        CHECK(visitor.copy() == kEveningWalk);
    }
    const std::string sets = withExpansions(R"([ "n64" , "dc" ])");
    const std::vector<u8> bytes(sets.begin(), sets.end());
    CanonicalCopyVisitor visitor = CanonicalCopyVisitor::overSourceText(CheckedBytesProxy(bytes));
    CHECK(visitor.visit(manifestShape()) == std::nullopt);
    CHECK(visitor.copy() == withExpansions(R"(["dc","n64"])"));
}
