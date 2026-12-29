#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/JsonTokenIterator.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

constexpr std::string_view kEveningWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":1,"max":4,"default":2}]})";

constexpr usize kMostBytesOfARefusal = 4'096;

struct FieldForm {
    std::string_view key;
    AddonWord form = AddonWord::End;
    AddonWord element = AddonWord::End;
};

constexpr std::array kFieldForms{
    FieldForm{"format", AddonWord::Integer},
    FieldForm{"id", AddonWord::String},
    FieldForm{"version", AddonWord::Array, AddonWord::Integer},
    FieldForm{"api", AddonWord::Integer},
    FieldForm{"draft", AddonWord::Integer},
    FieldForm{"title", AddonWord::String},
    FieldForm{"author", AddonWord::String},
    FieldForm{"summary", AddonWord::String},
    FieldForm{"license", AddonWord::String},
    FieldForm{"uses", AddonWord::Array, AddonWord::String},
    FieldForm{"provides", AddonWord::Array, AddonWord::Object},
    FieldForm{"palette", AddonWord::Array, AddonWord::Object},
    FieldForm{"settings", AddonWord::Array, AddonWord::Object},
    FieldForm{"kind", AddonWord::String},
    FieldForm{"name", AddonWord::String},
    FieldForm{"list", AddonWord::String},
    FieldForm{"ref", AddonWord::String},
    FieldForm{"scope", AddonWord::String},
    FieldForm{"type", AddonWord::String},
    FieldForm{"label", AddonWord::String},
    FieldForm{"min", AddonWord::Integer},
    FieldForm{"max", AddonWord::Integer},
    FieldForm{"default", AddonWord::Integer},
};

class ManifestWalkVisitor {
public:
    explicit ManifestWalkVisitor(const CheckedBytesProxy& manifest)
        : m_manifest(manifest), m_tokens(JsonTokenIterator::overPackageText(manifest)) {}

    std::optional<PackageRefusal> walk() {
        visit(FieldForm{"", AddonWord::Object});
        m_tokens.endDocument();
        return m_tokens.refusal();
    }

    usize members() const { return m_members; }

private:
    void visit(const FieldForm& field) {
        if (field.form == AddonWord::Object) {
            visitObject();
        } else if (field.form == AddonWord::Array) {
            visitArray(field);
        } else if (field.form == AddonWord::Integer) {
            m_tokens.readInteger();
        } else {
            m_tokens.readString();
        }
    }

    void visitObject() {
        if (!m_tokens.beginObject()) {
            return;
        }
        while (const std::optional<JsonText> key = m_tokens.nextKey()) {
            ++m_members;
            for (const FieldForm& field : kFieldForms) {
                if (spells(JsonTextIterator(m_manifest, *key), field.key)) {
                    visit(field);
                }
            }
        }
    }

    void visitArray(const FieldForm& field) {
        if (!m_tokens.beginArray()) {
            return;
        }
        while (m_tokens.nextElement()) {
            visit(FieldForm{field.key, field.element});
        }
    }

    CheckedBytesProxy m_manifest;
    JsonTokenIterator m_tokens;
    usize m_members = 0;
};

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
    };
}

} // namespace

TEST_CASE("the manifest that the hostile texts are made from is read to its end",
          "[addons][package]") {
    const test::HostilePackage package =
        test::HostilePackageBuilder().part("addon.json", kEveningWalk).build();
    const test::HostilePackageRecord& record = package.records.at(0);
    ManifestWalkVisitor walker(
        CheckedBytesProxy(package.bytes).slice(record.bodyOffset, record.bodyBytes));
    CHECK(kEveningWalk.size() == 447);
    CHECK(walker.walk() == std::nullopt);
    CHECK(walker.members() == 26);
}

TEST_CASE("each hostile text of the strict JSON is refused with its code and its place",
          "[addons][package]") {
    const std::vector<JsonVector> vectors = jsonVectors();
    REQUIRE(vectors.size() == 23);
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
        const std::optional<PackageRefusal> refusal = ManifestWalkVisitor(manifest).walk();
        const test::AllocationAccount account = ledger.finish();

        CHECK(refusal == PackageRefusal{.code = hostile.code,
                                        .place = hostile.place,
                                        .values = hostile.values});
        CHECK(ManifestWalkVisitor(manifest).walk() == refusal);
        CHECK(account.totalRequested <= kMostBytesOfARefusal);
    }
}
