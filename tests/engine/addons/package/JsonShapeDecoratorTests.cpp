#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/CanonicalCopyVisitor.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/ToldRefusalAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

using test::CanonicalCopyVisitor;
using test::SpecimenForm;
using test::SpecimenValue;
using Refusal = std::optional<PackageRefusal>;

constexpr std::array kRows{
    JsonKeyRow{.key = "api", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "title", .firstLevel = 1},
    JsonKeyRow{.key = "uses", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "assets", .required = true, .firstLevel = 2},
    JsonKeyRow{.key = "label", .firstLevel = 1},
};
constexpr std::array<std::string_view, 2> kReservedKeys{"class", "text"};
constexpr JsonRecordShape kManifest{.rows = kRows, .reservedKeys = kReservedKeys};
constexpr JsonRecordShape kDefinition{.rows = kRows, .record = AddonWord::Definition};
constexpr usize kMostKeys = 3;

class ShapedText {
public:
    explicit ShapedText(std::string_view text, bool isSource = false)
        : m_bytes(text.begin(), text.end()),
          m_shape(isSource ? JsonShapeDecorator::overSourceText(CheckedBytesProxy(m_bytes))
                           : JsonShapeDecorator::overPackageText(CheckedBytesProxy(m_bytes))) {}

    JsonShapeDecorator& shape() { return m_shape; }

    std::string characters(const std::optional<JsonText>& text) const {
        std::string out;
        if (text.has_value()) {
            appendCharacters(out, JsonTextIterator(CheckedBytesProxy(m_bytes), *text));
        }
        return out;
    }

private:
    std::vector<u8> m_bytes;
    JsonShapeDecorator m_shape;
};

PackageRefusal keyFault(AddonCode code, usize place, std::string_view key) {
    return PackageRefusal{.code = code, .place = place, .values = {RefusalValue::ofText(key)}};
}

PackageRefusal missing(usize place, std::string_view key, AddonWord record = AddonWord::Manifest) {
    return PackageRefusal{.code = AddonCode::ManifestMissingKey,
                          .place = place,
                          .values = {RefusalValue::ofText(key), RefusalValue::ofWord(record)}};
}

PackageRefusal unknown(usize place, std::string_view key, const RefusalValue& nearest,
                       AddonWord record = AddonWord::Manifest) {
    return PackageRefusal{
        .code = AddonCode::ManifestUnknownKey,
        .place = place,
        .values = {RefusalValue::ofText(key), RefusalValue::ofWord(record), nearest}};
}

PackageRefusal definitionFault(usize place, std::string_view key, AddonWord reason) {
    return PackageRefusal{.code = AddonCode::DefinitionField,
                          .place = place,
                          .values = {RefusalValue::ofInteger(place), RefusalValue::ofText(key),
                                     RefusalValue::ofWord(reason)}};
}

Refusal refusalOfRecord(std::string_view text, const JsonRecordShape& record,
                        std::optional<u16> level = 1) {
    ShapedText document(text);
    JsonShapeDecorator& shape = document.shape();
    if (level.has_value()) {
        shape.declareLevel(*level);
    }
    shape.beginRecord(record);
    while (shape.nextMember().has_value()) {
        shape.readInteger();
    }
    shape.endDocument();
    return shape.refusal();
}

Refusal refusalOfMap(std::string_view text) {
    ShapedText document(text);
    JsonShapeDecorator& shape = document.shape();
    shape.beginMap(kMostKeys);
    while (shape.nextMapKey().has_value()) {
        shape.takeInOrder();
        shape.readInteger();
    }
    shape.endDocument();
    return shape.refusal();
}

Refusal refusalOfSet(std::string_view elements) {
    constexpr std::array kSetRow{JsonKeyRow{.key = "s"}};
    ShapedText document(R"({"s":)" + std::string(elements) + "}");
    JsonShapeDecorator& shape = document.shape();
    shape.beginRecord(JsonRecordShape{.rows = kSetRow});
    shape.nextMember();
    shape.beginSet();
    while (shape.nextElement()) {
        shape.readString();
        shape.takeInOrder();
    }
    shape.nextMember();
    shape.endDocument();
    return shape.refusal();
}

Refusal refusalOfMarked(std::string_view value, EmptyMark mark, SpecimenForm form) {
    const std::string text = R"({"levels":)" + std::string(value) + "}";
    const std::vector<u8> bytes(text.begin(), text.end());
    const SpecimenValue item = SpecimenValue::of(SpecimenForm::String);
    return CanonicalCopyVisitor(CheckedBytesProxy(bytes))
        .visit(SpecimenValue::withMembers({{JsonKeyRow{.key = "levels", .emptyMark = mark},
                                            SpecimenValue::holding(form, item)}}));
}

SpecimenValue nestedRecords(usize depth) {
    SpecimenValue value = SpecimenValue::withMembers(
        {{JsonKeyRow{.key = "n"}, SpecimenValue::of(SpecimenForm::Integer)}});
    for (usize level = 1; level < depth; ++level) {
        value = SpecimenValue::withMembers({{JsonKeyRow{.key = "n"}, value}});
    }
    return value;
}

std::string nestedText(usize depth) {
    std::string text;
    for (usize level = 0; level < depth; ++level) {
        text += R"({"n":)";
    }
    return text + "1" + std::string(depth, '}');
}

std::vector<std::string> toldOf(ShapedText& document) {
    return test::ToldRefusalAdapter::told(document.shape().takeFindings().refusals);
}

} // namespace

TEST_CASE("a record's keys are given as the rows of its table, each at its place",
          "[addons][package]") {
    ShapedText document(R"({"api":1,"uses":2,"label":3})");
    JsonShapeDecorator& shape = document.shape();
    shape.declareLevel(1);
    REQUIRE(shape.beginRecord(kManifest));
    CHECK(shape.place() == 0);
    CHECK(shape.nextMember() == 0);
    CHECK(shape.place() == 1);
    CHECK(shape.readInteger() == 1);
    CHECK(shape.place() == 7);
    CHECK(shape.nextMember() == 2);
    CHECK(shape.readInteger() == 2);
    CHECK(shape.nextMember() == 4);
    CHECK(shape.readInteger() == 3);
    CHECK_FALSE(shape.nextMember().has_value());
    CHECK(shape.place() == 27);
    CHECK(shape.endDocument());
    CHECK(shape.refusal() == std::nullopt);
}

TEST_CASE("each fault of a record's key has its own code, at the key", "[addons][package]") {
    const RefusalValue none;
    struct Fault {
        std::string_view text;
        PackageRefusal refusal;
    };
    const std::array faults{
        Fault{R"({"api":1,"api":1})", keyFault(AddonCode::JsonDuplicateKey, 9, "api")},
        Fault{R"({"api":1,"title":2,"uses":3,"api":4})",
              keyFault(AddonCode::JsonDuplicateKey, 28, "api")},
        Fault{R"({"api":1,"class":2})", keyFault(AddonCode::ManifestReservedKey, 9, "class")},
        Fault{R"({"text":2})", keyFault(AddonCode::ManifestReservedKey, 1, "text")},
        Fault{R"({"api":1,"titel":2})", unknown(9, "titel", RefusalValue::ofText("title"))},
        Fault{R"({"api":1,"asset":2})", unknown(9, "asset", RefusalValue::ofText("assets"))},
        Fault{R"({"api":1,"provides":2})", unknown(9, "provides", none)},
        Fault{R"({"api":1,"A \"b\"":2})", unknown(9, R"(%41%20%22b%22)", none)},
        Fault{R"({"api":1,"uses":2,"title":3})", keyFault(AddonCode::JsonKeyOrder, 18, "title")},
        Fault{R"({"uses":1})", missing(1, "api")},
        Fault{R"({"api":1,"title":2,"label":3})", missing(19, "uses")},
        Fault{R"({"api":1,"title":2})", missing(18, "uses")},
        Fault{"{}", missing(1, "api")},
    };
    for (const Fault& fault : faults) {
        CAPTURE(fault.text);
        CHECK(refusalOfRecord(fault.text, kManifest) == fault.refusal);
    }
}

TEST_CASE("a key is judged by its level only once the level is declared", "[addons][package]") {
    const PackageRefusal above{.code = AddonCode::ManifestLevelKey,
                               .place = 18,
                               .values = {RefusalValue::ofText("assets"),
                                          RefusalValue::ofInteger(2), RefusalValue::ofInteger(1)}};
    constexpr std::string_view kWithAssets = R"({"api":1,"uses":2,"assets":3})";
    CHECK(refusalOfRecord(kWithAssets, kManifest, 1) == above);
    CHECK(refusalOfRecord(kWithAssets, kManifest, 2) == std::nullopt);
    CHECK(refusalOfRecord(kWithAssets, kManifest, std::nullopt) == std::nullopt);
    CHECK(refusalOfRecord(R"({"assets":3})", kManifest, std::nullopt) == missing(1, "api"));
}

TEST_CASE("a required key is missed only from the level that brings it", "[addons][package]") {
    constexpr std::string_view kWithoutAssets = R"({"api":1,"uses":2,"label":3})";
    CHECK(refusalOfRecord(kWithoutAssets, kManifest, 1) == std::nullopt);
    CHECK(refusalOfRecord(kWithoutAssets, kManifest, 2) == missing(18, "assets"));
    CHECK(refusalOfRecord(R"({"api":1,"uses":2})", kManifest, 1) == std::nullopt);
    CHECK(refusalOfRecord(R"({"api":1,"uses":2})", kManifest, 2) == missing(17, "assets"));
}

TEST_CASE("a key's level is judged before its order and before what is missing",
          "[addons][package]") {
    const auto above = [](usize place) {
        return PackageRefusal{.code = AddonCode::ManifestLevelKey,
                              .place = place,
                              .values = {RefusalValue::ofText("assets"), RefusalValue::ofInteger(2),
                                         RefusalValue::ofInteger(1)}};
    };
    CHECK(refusalOfRecord(R"({"api":1,"uses":2,"label":3,"assets":4})", kManifest) == above(28));
    CHECK(refusalOfRecord(R"({"api":1,"assets":4})", kManifest) == above(9));
}

TEST_CASE("the faults of a definition's keys are faults of its fields", "[addons][package]") {
    CHECK(refusalOfRecord(R"({"api":1,"titel":2})", kDefinition) ==
          definitionFault(9, "titel", AddonWord::UnknownKey));
    CHECK(refusalOfRecord(R"({"api":1,"uses":2,"assets":3})", kDefinition) ==
          definitionFault(18, "assets", AddonWord::UnknownKey));
    CHECK(refusalOfRecord(R"({"api":1,"label":2})", kDefinition) ==
          definitionFault(9, "uses", AddonWord::MissingKey));
    CHECK(refusalOfRecord(R"({"api":1})", kDefinition) ==
          definitionFault(8, "uses", AddonWord::MissingKey));
    CHECK(refusalOfRecord(R"({"api":1,"api":2})", kDefinition) ==
          keyFault(AddonCode::JsonDuplicateKey, 9, "api"));
    CHECK(refusalOfRecord(R"({"api":1,"uses":2,"title":3})", kDefinition) ==
          keyFault(AddonCode::JsonKeyOrder, 18, "title"));
}

TEST_CASE("the next key of a record can be asked for before it is judged", "[addons][package]") {
    ShapedText document(R"({"api":1,"class":2})");
    JsonShapeDecorator& shape = document.shape();
    REQUIRE(shape.beginRecord(kManifest));
    CHECK(shape.nextMemberIs("api"));
    CHECK_FALSE(shape.nextMemberIs("title"));
    CHECK(shape.nextMember() == 0);
    CHECK(shape.readInteger() == 1);
    CHECK(shape.nextMemberIs("class"));
    CHECK_FALSE(shape.refusal().has_value());
    CHECK(shape.nextMember() == std::nullopt);
    CHECK(shape.refusal() == keyFault(AddonCode::ManifestReservedKey, 9, "class"));
}

TEST_CASE("a record whose end was looked at still misses its required keys", "[addons][package]") {
    ShapedText cut(R"({"api":1})");
    REQUIRE(cut.shape().beginRecord(kManifest));
    REQUIRE(cut.shape().nextMember() == 0);
    REQUIRE(cut.shape().readInteger() == 1);
    CHECK_FALSE(cut.shape().nextMemberIs("uses"));
    CHECK_FALSE(cut.shape().nextMemberIs("uses"));
    CHECK_FALSE(cut.shape().refusal().has_value());
    CHECK(cut.shape().nextMember() == std::nullopt);
    CHECK(cut.shape().refusal() == missing(8, "uses"));

    ShapedText broken(R"({"api":1, "uses":2})");
    REQUIRE(broken.shape().beginRecord(kManifest));
    REQUIRE(broken.shape().nextMember() == 0);
    REQUIRE(broken.shape().readInteger() == 1);
    CHECK_FALSE(broken.shape().nextMemberIs("uses"));
    CHECK(broken.shape().refusal() ==
          PackageRefusal{.code = AddonCode::JsonWhitespace, .place = 9});
}

TEST_CASE("a key that was looked at must be judged before its value is read", "[addons][package]") {
    ShapedText document(R"({"api":1})");
    REQUIRE(document.shape().beginRecord(kManifest));
    REQUIRE(document.shape().nextMemberIs("api"));
    CHECK_THROWS_AS(document.shape().readInteger(), CheckedAccessError);
    CHECK(document.shape().nextMember() == 0);
    CHECK(document.shape().readInteger() == 1);

    ShapedText map(R"({"api":1})");
    REQUIRE(map.shape().beginMap(kMostKeys));
    CHECK_THROWS_AS(map.shape().nextMemberIs("api"), CheckedAccessError);
}

TEST_CASE("each record keeps the count of its own keys", "[addons][package]") {
    const SpecimenValue integer = SpecimenValue::of(SpecimenForm::Integer);
    const SpecimenValue entry =
        SpecimenValue::withMembers({{JsonKeyRow{.key = "kind"}, integer},
                                    {JsonKeyRow{.key = "name", .required = true}, integer}},
                                   AddonWord::Provides);
    const SpecimenValue document = SpecimenValue::withMembers(
        {{JsonKeyRow{.key = "kind"}, integer},
         {JsonKeyRow{.key = "provides"}, SpecimenValue::holding(SpecimenForm::List, entry)},
         {JsonKeyRow{.key = "name", .required = true}, integer}});
    const auto refusalOf = [&](std::string_view text) {
        const std::vector<u8> bytes(text.begin(), text.end());
        return CanonicalCopyVisitor(CheckedBytesProxy(bytes)).visit(document);
    };
    CHECK(refusalOf(R"({"kind":1,"provides":[{"kind":1,"name":2},{"name":2}],"name":3})") ==
          std::nullopt);
    CHECK(refusalOf(R"({"provides":[{"kind":1}],"name":3})") ==
          missing(22, "name", AddonWord::Provides));
    CHECK(refusalOf(R"({"provides":[{"nane":1}],"name":3})") ==
          unknown(14, "nane", RefusalValue::ofText("name"), AddonWord::Provides));
    CHECK(refusalOf(R"({"provides":[{"name":2}]})") == missing(24, "name"));
    CHECK(refusalOf(R"({"provides":[{"name":2}],"kind":1})") ==
          keyFault(AddonCode::JsonKeyOrder, 25, "kind"));
}

TEST_CASE("a map's keys ascend and none comes twice", "[addons][package]") {
    CHECK(refusalOfMap(R"({"a":1,"ab":2,"b":3})") == std::nullopt);
    CHECK(refusalOfMap(R"({"\"":1,"#":2,"\\":3})") == std::nullopt);
    CHECK(refusalOfMap(R"({"b":1,"a":2})") == keyFault(AddonCode::JsonKeyOrder, 7, "a"));
    CHECK(refusalOfMap(R"({"\\":1,"\"":2})") == keyFault(AddonCode::JsonKeyOrder, 8, "%22"));
    CHECK(refusalOfMap(R"({"a":1,"a":2})") == keyFault(AddonCode::JsonDuplicateKey, 7, "a"));
    CHECK(refusalOfMap(R"({"a":1,"b":2,"a":3})") == keyFault(AddonCode::JsonDuplicateKey, 13, "a"));
    CHECK(refusalOfMap(R"({"a":1,"c":2,"b":3})") == keyFault(AddonCode::JsonKeyOrder, 13, "b"));
}

TEST_CASE("a map's key is handed over before its order is judged", "[addons][package]") {
    ShapedText document(R"({"b":1,"a":2})");
    JsonShapeDecorator& shape = document.shape();
    REQUIRE(shape.beginMap(kMostKeys));
    CHECK(document.characters(shape.nextMapKey()) == "b");
    CHECK(shape.takeInOrder());
    CHECK(shape.readInteger() == 1);
    CHECK(document.characters(shape.nextMapKey()) == "a");
    CHECK(shape.refusal() == std::nullopt);

    const PackageRefusal misspelt = definitionFault(shape.place(), "a", AddonWord::LevelKey);
    shape.refuse(misspelt);
    CHECK_FALSE(shape.takeInOrder());
    CHECK(shape.refusal() == misspelt);
}

TEST_CASE("a map takes no more keys than its reader allows", "[addons][package]") {
    CHECK(refusalOfMap(R"({"a":1,"b":2,"c":3})") == std::nullopt);
    CHECK_THROWS_AS(refusalOfMap(R"({"a":1,"b":2,"c":3,"d":4})"), CheckedAccessError);

    ShapedText document(R"({"a":1})");
    JsonShapeDecorator& shape = document.shape();
    REQUIRE(shape.beginMap(0));
    CHECK(document.characters(shape.nextMapKey()) == "a");
    const PackageRefusal tooMany{
        .code = AddonCode::DefinitionCount,
        .place = 0,
        .values = {RefusalValue::ofInteger(1), RefusalValue::ofInteger(0)}};
    shape.refuse(tooMany);
    CHECK_FALSE(shape.nextMapKey().has_value());
    CHECK(shape.refusal() == tooMany);
}

TEST_CASE("a set ascends and none of its elements comes twice", "[addons][package]") {
    const auto outOfOrder = [](usize place) {
        return PackageRefusal{.code = AddonCode::JsonSetOrder, .place = place};
    };
    CHECK(refusalOfSet("[]") == std::nullopt);
    CHECK(refusalOfSet(R"(["dc"])") == std::nullopt);
    CHECK(refusalOfSet(R"(["dc","n64"])") == std::nullopt);
    CHECK(refusalOfSet(R"(["a","ab","b"])") == std::nullopt);
    CHECK(refusalOfSet(R"(["n64","dc"])") == outOfOrder(12));
    CHECK(refusalOfSet(R"(["dc","dc"])") == outOfOrder(11));
    CHECK(refusalOfSet(R"(["a","c","b"])") == outOfOrder(14));
    CHECK(refusalOfSet(R"(["a","b","a"])") == outOfOrder(14));
}

TEST_CASE("a set's element is handed over before its order is judged", "[addons][package]") {
    constexpr std::array kSetRow{JsonKeyRow{.key = "s"}};
    ShapedText document(R"({"s":["n64","dx"]})");
    JsonShapeDecorator& shape = document.shape();
    REQUIRE(shape.beginRecord(JsonRecordShape{.rows = kSetRow}));
    REQUIRE(shape.nextMember() == 0);
    REQUIRE(shape.beginSet());
    REQUIRE(shape.nextElement());
    CHECK(document.characters(shape.readString()) == "n64");
    CHECK(shape.takeInOrder());
    REQUIRE(shape.nextElement());
    CHECK(document.characters(shape.readString()) == "dx");
    const PackageRefusal strange{.code = AddonCode::ManifestExpansion, .place = shape.place()};
    shape.refuse(strange);
    CHECK_FALSE(shape.takeInOrder());
    CHECK(shape.refusal() == strange);
}

TEST_CASE("a list keeps its order and may repeat", "[addons][package]") {
    CHECK(refusalOfMarked(R"(["b","a","a"])", EmptyMark::NotOptional, SpecimenForm::List) ==
          std::nullopt);
}

TEST_CASE("an empty value that means an absent one is refused where it stands",
          "[addons][package]") {
    const PackageRefusal empty = keyFault(AddonCode::JsonEmptyOptional, 10, "levels");
    for (const SpecimenForm form : {SpecimenForm::List, SpecimenForm::Set, SpecimenForm::Map}) {
        CAPTURE(static_cast<u32>(form));
        const bool isMap = form == SpecimenForm::Map;
        const std::string_view nothing = isMap ? "{}" : "[]";
        const std::string_view something = isMap ? R"({"a":"b"})" : R"(["a"])";
        CHECK(refusalOfMarked(nothing, EmptyMark::MeansAbsent, form) == empty);
        CHECK(refusalOfMarked(nothing, EmptyMark::NotOptional, form) == std::nullopt);
        for (const EmptyMark mark :
             {EmptyMark::MeansAbsent, EmptyMark::NotOptional, EmptyMark::IsRefused}) {
            CHECK(refusalOfMarked(something, mark, form) == std::nullopt);
        }
    }
}

TEST_CASE("an empty value that is refused waits for the code of its own field",
          "[addons][package]") {
    constexpr std::array kLevelsRow{JsonKeyRow{.key = "levels", .emptyMark = EmptyMark::IsRefused}};
    for (const SpecimenForm form : {SpecimenForm::List, SpecimenForm::Set, SpecimenForm::Map}) {
        CAPTURE(static_cast<u32>(form));
        CHECK_THROWS_AS(
            refusalOfMarked(form == SpecimenForm::Map ? "{}" : "[]", EmptyMark::IsRefused, form),
            CheckedAccessError);
    }

    ShapedText document(R"({"levels":[]})");
    JsonShapeDecorator& shape = document.shape();
    REQUIRE(shape.beginRecord(JsonRecordShape{.rows = kLevelsRow}));
    REQUIRE(shape.nextMember() == 0);
    REQUIRE(shape.beginSet());
    const PackageRefusal empty = definitionFault(shape.place(), "levels", AddonWord::Empty);
    REQUIRE_FALSE(shape.nextElement());
    CHECK(shape.refusal() == std::nullopt);
    shape.refuse(empty);
    CHECK_FALSE(shape.nextMember().has_value());
    CHECK_FALSE(shape.endDocument());
    CHECK(shape.refusal() == empty);
}

TEST_CASE("the mark of a member says nothing of the lists inside it", "[addons][package]") {
    const SpecimenValue inner =
        SpecimenValue::holding(SpecimenForm::List, SpecimenValue::of(SpecimenForm::Integer));
    const std::string_view text = R"({"levels":[[],[]]})";
    const std::vector<u8> bytes(text.begin(), text.end());
    for (const EmptyMark mark : {EmptyMark::MeansAbsent, EmptyMark::IsRefused}) {
        CHECK(CanonicalCopyVisitor(CheckedBytesProxy(bytes))
                  .visit(SpecimenValue::withMembers(
                      {{JsonKeyRow{.key = "levels", .emptyMark = mark},
                        SpecimenValue::holding(SpecimenForm::List, inner)}})) == std::nullopt);
    }
}

TEST_CASE("the first refusal stays, whoever made it, and nothing is given after it",
          "[addons][package]") {
    const PackageRefusal own{.code = AddonCode::ManifestId, .place = 7};
    const auto givesNothing = [](JsonShapeDecorator& shape) {
        return !shape.beginRecord(kManifest) && !shape.nextMember().has_value() &&
               !shape.beginMap(kMostKeys) && !shape.nextMapKey().has_value() &&
               !shape.beginList() && !shape.beginSet() && !shape.nextElement() &&
               !shape.takeInOrder() && !shape.readString().has_value() &&
               !shape.readInteger().has_value() && !shape.readDecimal().has_value() &&
               !shape.readBoolean().has_value() && !shape.endDocument();
    };

    ShapedText judged(R"({"api":1,"uses":2})");
    REQUIRE(judged.shape().beginRecord(kManifest));
    REQUIRE(judged.shape().nextMember() == 0);
    judged.shape().refuse(own);
    CHECK(givesNothing(judged.shape()));
    judged.shape().refuse(PackageRefusal{.code = AddonCode::ManifestText});
    CHECK(judged.shape().refusal() == own);

    ShapedText broken(R"({"api":x})");
    REQUIRE(broken.shape().beginRecord(kManifest));
    REQUIRE(broken.shape().nextMember() == 0);
    CHECK_FALSE(broken.shape().readInteger().has_value());
    broken.shape().refuse(own);
    CHECK(broken.shape().refusal() == PackageRefusal{.code = AddonCode::JsonLiteral, .place = 7});
    CHECK(givesNothing(broken.shape()));
}

TEST_CASE("values pass through as the strict reader gives them", "[addons][package]") {
    constexpr std::array kValueRows{JsonKeyRow{.key = "s"}, JsonKeyRow{.key = "i"},
                                    JsonKeyRow{.key = "d"}, JsonKeyRow{.key = "b"}};
    ShapedText document(R"({"s":"a\"b","i":-12,"d":0.25,"b":true})");
    JsonShapeDecorator& shape = document.shape();
    REQUIRE(shape.beginRecord(JsonRecordShape{.rows = kValueRows}));
    CHECK(shape.nextMember() == 0);
    CHECK(document.characters(shape.readString()) == "a\"b");
    CHECK(shape.nextMember() == 1);
    CHECK(shape.readInteger() == -12);
    CHECK(shape.nextMember() == 2);
    CHECK(shape.readDecimal() == 2'500);
    CHECK(shape.nextMember() == 3);
    CHECK(shape.readBoolean() == true);
    CHECK_FALSE(shape.nextMember().has_value());
    CHECK(shape.endDocument());
}

TEST_CASE("bytes after the document and a cut document are still refused", "[addons][package]") {
    constexpr std::string_view kSound = R"({"api":1,"uses":2})";
    CHECK(refusalOfRecord(std::string(kSound) + "\n", kManifest) ==
          PackageRefusal{.code = AddonCode::JsonTrailing, .place = kSound.size()});
    for (usize length = 0; length < kSound.size(); ++length) {
        CAPTURE(length);
        CHECK(refusalOfRecord(kSound.substr(0, length), kManifest) ==
              PackageRefusal{.code = AddonCode::JsonTruncated, .place = length});
    }
}

TEST_CASE("eight levels are read and the ninth is refused", "[addons][package]") {
    const auto refusalAt = [](usize depth) {
        const std::string text = nestedText(depth);
        const std::vector<u8> bytes(text.begin(), text.end());
        return CanonicalCopyVisitor(CheckedBytesProxy(bytes)).visit(nestedRecords(depth));
    };
    CHECK(refusalAt(PackageLimits::kDeepestJson) == std::nullopt);
    CHECK(refusalAt(PackageLimits::kDeepestJson + 1) ==
          PackageRefusal{.code = AddonCode::JsonDepth, .place = 40});
}

TEST_CASE("a question about a shape out of its turn is a fault of the asker", "[addons][package]") {
    const auto begun = [](std::string_view text) {
        ShapedText document(text);
        document.shape().beginRecord(kManifest);
        return document;
    };
    ShapedText inRecord = begun(R"({"api":1,"uses":2})");
    CHECK_THROWS_AS(inRecord.shape().nextMapKey(), CheckedAccessError);
    CHECK_THROWS_AS(inRecord.shape().nextElement(), CheckedAccessError);
    CHECK_THROWS_AS(inRecord.shape().takeInOrder(), CheckedAccessError);

    ShapedText inMap(R"({"api":1})");
    REQUIRE(inMap.shape().beginMap(kMostKeys));
    CHECK_THROWS_AS(inMap.shape().nextMember(), CheckedAccessError);
    REQUIRE(inMap.shape().nextMapKey().has_value());
    CHECK_THROWS_AS(inMap.shape().readInteger(), CheckedAccessError);
    CHECK(inMap.shape().takeInOrder());
    CHECK_THROWS_AS(inMap.shape().takeInOrder(), CheckedAccessError);
    CHECK(inMap.shape().readInteger() == 1);
}

TEST_CASE("a set holds strings, each of which is taken in order", "[addons][package]") {
    static constexpr std::array kSetRow{JsonKeyRow{.key = "s"}};
    const auto inSet = [](std::string_view text) {
        ShapedText document(text);
        document.shape().beginRecord(JsonRecordShape{.rows = kSetRow});
        document.shape().nextMember();
        document.shape().beginSet();
        document.shape().nextElement();
        return document;
    };
    ShapedText numbers = inSet(R"({"s":[1,2]})");
    CHECK_THROWS_AS(numbers.shape().readInteger(), CheckedAccessError);
    CHECK_THROWS_AS(numbers.shape().readDecimal(), CheckedAccessError);
    CHECK_THROWS_AS(numbers.shape().readBoolean(), CheckedAccessError);
    CHECK_THROWS_AS(numbers.shape().beginList(), CheckedAccessError);
    CHECK_THROWS_AS(numbers.shape().beginSet(), CheckedAccessError);
    CHECK_THROWS_AS(numbers.shape().beginMap(kMostKeys), CheckedAccessError);
    CHECK_THROWS_AS(numbers.shape().beginRecord(kManifest), CheckedAccessError);

    ShapedText words = inSet(R"({"s":["a","b"]})");
    REQUIRE(words.shape().readString().has_value());
    CHECK_THROWS_AS(words.shape().nextElement(), CheckedAccessError);
}

TEST_CASE("a record's table has room for thirty-two rows", "[addons][package]") {
    std::vector<std::string> names;
    for (char first = 'a'; first <= 'z'; ++first) {
        names.emplace_back(1, first);
    }
    for (char second = 'a'; names.size() < JsonShapeDecorator::kMostRows; ++second) {
        names.push_back(std::string("z") + second);
    }
    std::vector<JsonKeyRow> rows;
    std::string text = "{";
    for (const std::string& name : names) {
        rows.push_back(JsonKeyRow{.key = name, .required = true});
        text += (rows.size() == 1 ? "\"" : ",\"") + name + "\":1";
    }
    text += '}';
    CHECK(refusalOfRecord(text, JsonRecordShape{.rows = rows}) == std::nullopt);
    rows.push_back(JsonKeyRow{.key = "zz"});
    CHECK_THROWS_AS(refusalOfRecord(text, JsonRecordShape{.rows = rows}), CheckedAccessError);
}

TEST_CASE("a record takes the longer table that its first member asks for", "[addons][package]") {
    constexpr JsonRecordShape kShort{.rows = std::span(kRows).first(1),
                                     .record = AddonWord::Provides};
    const auto refusalOfExtended = [kShort](std::string_view text) {
        ShapedText document(text);
        JsonShapeDecorator& shape = document.shape();
        shape.declareLevel(1);
        shape.beginRecord(kShort);
        while (const std::optional<usize> member = shape.nextMember()) {
            shape.readInteger();
            if (*member == 0) {
                shape.extendRecord(kRows);
            }
        }
        shape.endDocument();
        return shape.refusal();
    };
    CHECK(refusalOfExtended(R"({"api":1,"title":2,"uses":3})") == std::nullopt);
    CHECK(refusalOfExtended(R"({"api":1})") == missing(8, "uses", AddonWord::Provides));
    CHECK(refusalOfExtended(R"({"api":1,"uses":2,"title":3})") ==
          keyFault(AddonCode::JsonKeyOrder, 18, "title"));
    CHECK(refusalOfExtended(R"({"title":1})") ==
          unknown(1, "title", RefusalValue{}, AddonWord::Provides));
}

TEST_CASE("the table of a record is replaced by a longer one only", "[addons][package]") {
    ShapedText document(R"({"api":1})");
    JsonShapeDecorator& shape = document.shape();
    shape.beginRecord(kManifest);
    CHECK_THROWS_AS(shape.extendRecord(std::span(kRows).first(4)), CheckedAccessError);
    const std::vector<JsonKeyRow> tooLong(JsonShapeDecorator::kMostRows + 1);
    CHECK_THROWS_AS(shape.extendRecord(tooLong), CheckedAccessError);

    ShapedText map("{}");
    REQUIRE(map.shape().beginMap(kMostKeys));
    CHECK_THROWS_AS(map.shape().extendRecord(kRows), CheckedAccessError);
}

TEST_CASE("the keys of a record are judged without asking for memory", "[addons][package]") {
    ShapedText document(R"({"api":1,"title":2,"uses":3,"label":4})");
    JsonShapeDecorator& shape = document.shape();
    shape.declareLevel(1);
    shape.beginRecord(kManifest);
    test::AllocationLedgerObserver ledger;
    usize members = 0;
    while (shape.nextMember().has_value()) {
        shape.readInteger();
        ++members;
    }
    const test::AllocationAccount account = ledger.finish();
    CHECK(members == 4);
    CHECK(account.requests == 0);
}

TEST_CASE("the row of a key takes over what the field of a kind says of it", "[addons][package]") {
    const JsonKeyRow row = JsonKeyRow::of(KindField{.key = "stages",
                                                    .form = KindFieldForm::LevelMap,
                                                    .required = true,
                                                    .firstLevel = 3,
                                                    .emptyMark = EmptyMark::IsRefused});
    CHECK(row.key == "stages");
    CHECK(row.required);
    CHECK(row.firstLevel == 3);
    CHECK(row.emptyMark == EmptyMark::IsRefused);
}

TEST_CASE("a record of an author is given in the order of its rows, and its strays are told first",
          "[addons][package]") {
    ShapedText document(R"({"uses":3,"odd":0,"api":1,"uses":9,"class":0,"title":2})", true);
    JsonShapeDecorator& shape = document.shape();
    shape.declareLevel(1);
    REQUIRE(shape.beginRecord(kManifest));
    CHECK(shape.place() == 0);
    CHECK(shape.refusal() == std::nullopt);
    CHECK(shape.refusalCount() == 3);
    CHECK(shape.nextMemberIs("api"));
    CHECK(shape.nextMemberIs("api"));
    for (const s64 expected : {1, 2, 3}) {
        CHECK(shape.nextMember() == static_cast<usize>(expected - 1));
        CHECK(shape.readInteger() == expected);
    }
    CHECK_FALSE(shape.nextMemberIs("label"));
    CHECK(shape.nextMember() == std::nullopt);
    CHECK(shape.depth() == 0);
    CHECK(shape.endDocument());
    CHECK(toldOf(document) == std::vector<std::string>{"manifest.unknown-key@10 'odd' manifest",
                                                       "json.duplicate-key@26 'uses'",
                                                       "manifest.reserved-key@35 'class'"});
}

TEST_CASE("the strays of a record whose table grows are told only when the table is known",
          "[addons][package]") {
    const std::string text = R"({"label":2,"odd":0,"api":1})";
    const std::span<const JsonKeyRow> rows(kRows);
    const JsonRecordShape opening{.rows = rows.first(1), .isKnownLater = true};
    ShapedText unknown(text, true);
    unknown.shape().beginRecord(opening);
    CHECK(unknown.shape().nextMember() == 0U);
    unknown.shape().readInteger();
    CHECK(unknown.shape().nextMember() == std::nullopt);
    CHECK(unknown.shape().refusalCount() == 0);

    ShapedText extended(text, true);
    JsonShapeDecorator& shape = extended.shape();
    constexpr std::array kGrown{kRows.at(0), kRows.at(4)};
    shape.beginRecord(opening);
    CHECK(shape.nextMember() == 0U);
    shape.readInteger();
    shape.extendRecord(kGrown);
    CHECK(shape.nextMember() == 1U);
    CHECK(shape.readInteger() == 2);
    CHECK(shape.nextMember() == std::nullopt);
    CHECK(toldOf(extended) == std::vector<std::string>{"manifest.unknown-key@11 'odd' manifest"});
}

TEST_CASE("a refusal of an author's text stands until its reader passes over it",
          "[addons][package]") {
    ShapedText document(R"({"api":"x","title":[1,"y",3],"uses":4})", true);
    JsonShapeDecorator& shape = document.shape();
    shape.declareLevel(1);
    shape.beginRecord(kManifest);
    const usize record = shape.depth();
    shape.nextMember();
    CHECK_FALSE(shape.passOver(record));
    CHECK(shape.readInteger() == std::nullopt);
    CHECK(shape.refusalCount() == 1);
    CHECK(shape.nextMember() == std::nullopt);
    CHECK(shape.passOver(record));
    CHECK(shape.refusal() == std::nullopt);
    CHECK(shape.refusalCount() == 1);
    CHECK(shape.nextMember() == 1U);
    REQUIRE(shape.beginList());
    const usize list = shape.depth();
    std::string read;
    while (shape.nextElement()) {
        read += std::to_string(shape.readInteger().value_or(0));
        read += "/" + std::to_string(shape.elementNumber()) + " ";
        shape.passOver(list);
    }
    CHECK(read == "1/0 0/1 3/2 ");
    CHECK(shape.nextMember() == 2U);
    shape.refuse(PackageRefusal{.code = AddonCode::ManifestExpansion, .place = 1});
    shape.refuse(PackageRefusal{.code = AddonCode::ManifestModule, .place = 2});
    shape.passOver(record);
    CHECK(shape.nextMember() == std::nullopt);
    CHECK(shape.endDocument());
    CHECK(toldOf(document) == std::vector<std::string>{"json.type@7 'api' integer",
                                                       "json.type@22 'title' integer",
                                                       "manifest.expansion@1"});
}

TEST_CASE("a refusal of a package stands for good, whoever passes over it", "[addons][package]") {
    ShapedText document(R"({"api":"x"})");
    JsonShapeDecorator& shape = document.shape();
    shape.beginRecord(kManifest);
    shape.nextMember();
    shape.readInteger();
    shape.giveUp();
    CHECK(shape.passOver(1));
    CHECK(shape.refusal().has_value());
    CHECK(shape.refusalCount() == 1);
    CHECK_FALSE(shape.readsSource());
}

TEST_CASE("refusals are kept in canonical order, however late the reader finds them",
          "[addons][package]") {
    ShapedText document(R"({"title":["a","b"],"api":1})", true);
    JsonShapeDecorator& shape = document.shape();
    const auto refuseAt = [&shape](u64 place) {
        const usize depth = shape.depth();
        shape.refuse(PackageRefusal{.code = AddonCode::ManifestExpansion, .place = place});
        shape.passOver(depth);
    };
    shape.beginRecord(kManifest);
    refuseAt(1);
    shape.nextMember();
    shape.readInteger();
    refuseAt(2);
    shape.nextMember();
    shape.beginList();
    refuseAt(3);
    shape.nextElement();
    shape.readString();
    refuseAt(4);
    refuseAt(5);
    shape.nextElement();
    shape.readString();
    CHECK_FALSE(shape.nextElement());
    refuseAt(6);
    refuseAt(7);
    const std::vector<PackageRefusal> kept = shape.takeFindings().refusals;
    std::vector<u64> places;
    std::vector<SourceRank> ranks;
    for (const PackageRefusal& refusal : kept) {
        places.push_back(refusal.place.value_or(0));
        ranks.push_back(refusal.source.value_or(SourcePosition{}).rank);
    }
    constexpr u32 kAfterTheLast = std::numeric_limits<u32>::max();
    CHECK(places == std::vector<u64>{1, 2, 3, 4, 5, 6, 7});
    CHECK(ranks == std::vector<SourceRank>{
                       {0}, {1}, {2}, {2, 1}, {2, 1}, {2, kAfterTheLast}, {2, kAfterTheLast}});
}

TEST_CASE("a reader that gives up keeps its refusals and gives nothing more", "[addons][package]") {
    ShapedText document(R"({"api":"x","title":2})", true);
    JsonShapeDecorator& shape = document.shape();
    shape.beginRecord(kManifest);
    shape.nextMember();
    shape.readInteger();
    shape.passOver(1);
    shape.giveUp();
    CHECK(shape.nextMember() == std::nullopt);
    CHECK(shape.passOver(1));
    CHECK(shape.nextMember() == std::nullopt);
    const SourceFindings findings = shape.takeFindings();
    CHECK(findings.refusals.size() == 1);
    CHECK_FALSE(findings.complete);
    ShapedText sound("{}", true);
    CHECK_THROWS_AS(sound.shape().giveUp(), CheckedAccessError);
}

TEST_CASE("a set of an author with too many elements never closes as if it had been read",
          "[addons][package]") {
    std::string text = R"({"api":[)";
    for (char letter = 'a'; letter <= 'r'; ++letter) {
        text += (letter == 'a' ? "\"" : ",\"") + std::string(1, letter) + "\"";
    }
    const auto readKeptElements = [](JsonShapeDecorator& shape) {
        shape.beginRecord(kManifest);
        shape.nextMember();
        shape.beginSet();
        const usize set = shape.depth();
        for (usize index = 0; index < SourceMemberIterator::kMostSetElements + 1; ++index) {
            REQUIRE(shape.nextElement());
            shape.readString();
            shape.takeInOrder();
        }
        return set;
    };
    ShapedText unrefused(text + "]}", true);
    readKeptElements(unrefused.shape());
    CHECK_THROWS_AS(unrefused.shape().nextElement(), CheckedAccessError);

    ShapedText refused(text + "]}", true);
    const usize set = readKeptElements(refused.shape());
    refused.shape().refuse(PackageRefusal{.code = AddonCode::ManifestExpansion, .place = 1});
    refused.shape().passOver(set);
    CHECK_FALSE(refused.shape().nextElement());
    CHECK(refused.shape().depth() == set - 1);
}
