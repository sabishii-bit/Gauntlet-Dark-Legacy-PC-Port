#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/ManifestHeadBuilder.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::ManifestReading;
using test::ManifestTables;
using test::SpecimenCatalogFactory;
using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kRest =
    R"("title":"T","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}]})";

RefusalValue number(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

std::string manifestWith(std::string_view format, std::string_view id, std::string_view version,
                         std::string_view level) {
    return R"({"format":)" + std::string(format) + R"(,"id":)" + std::string(id) +
           R"(,"version":)" + std::string(version) + "," + std::string(level) + "," +
           std::string(kRest);
}

std::string withFormat(std::string_view format) {
    return manifestWith(format, R"("evening-walk")", "[1,0,0]", R"("api":1,"draft":1)");
}

std::string withId(std::string_view id) {
    return manifestWith("1", id, "[1,0,0]", R"("api":1,"draft":1)");
}

std::string withVersion(std::string_view version) {
    return manifestWith("1", R"("evening-walk")", version, R"("api":1,"draft":1)");
}

std::string withLevel(std::string_view level) {
    return manifestWith("1", R"("evening-walk")", "[1,0,0]", level);
}

Refusal refusalOf(std::string_view manifest, const ManifestTables& tables = {}) {
    return BuiltManifestFacade::read(manifest, tables).refusal;
}

PackageRefusal draftFault(usize place, s64 declared, const RefusalValue& found, s64 needs) {
    return PackageRefusal{.code = AddonCode::ApiDraft,
                          .place = place,
                          .values = {number(declared), found, number(needs)}};
}

ManifestTables twoLevels() {
    return ManifestTables{.levels = SpecimenCatalogFactory::levels()};
}

} // namespace

TEST_CASE("the head of a manifest is read into its numbers and its id", "[addons][package]") {
    const ManifestReading reading = BuiltManifestFacade::read(
        manifestWith("1", R"("evening-walk")", "[1,0,65535]", R"("api":1,"draft":1)"));
    REQUIRE_FALSE(reading.refusal.has_value());
    CHECK(reading.manifest.format == 1);
    CHECK(reading.characters(reading.manifest.id) == "evening-walk");
    CHECK(reading.manifest.version == VersionNumbers{1, 0, 65535});
    CHECK(reading.manifest.api == 1);
    CHECK(reading.manifest.draft == 1);
}

TEST_CASE("the format of a manifest is the one of the header", "[addons][package]") {
    const auto fault = [](s64 found) {
        return PackageRefusal{
            .code = AddonCode::ManifestFormat, .place = 10, .values = {number(found)}};
    };
    CHECK(refusalOf(withFormat("2")) == fault(2));
    CHECK(refusalOf(withFormat("0")) == fault(0));
    CHECK(refusalOf(withFormat("-1")) == fault(-1));
    CHECK(refusalOf(withFormat("65537")) == fault(65'537));
    CHECK(refusalOf(withFormat("2"), ManifestTables{.headerFormat = 2}) == std::nullopt);
    CHECK(refusalOf(withFormat("1"), ManifestTables{.headerFormat = 2}) == fault(1));
}

TEST_CASE("an add-on id that breaks a rule is refused with the first rule it breaks",
          "[addons][package]") {
    const auto fault = [](AddonWord reason) {
        return PackageRefusal{
            .code = AddonCode::ManifestId, .place = 17, .values = {RefusalValue::ofWord(reason)}};
    };
    CHECK(refusalOf(withId(R"("ab")")) == fault(AddonWord::Length));
    CHECK(refusalOf(withId("\"" + std::string(33, 'a') + "\"")) == fault(AddonWord::Length));
    CHECK(refusalOf(withId(R"("Evening-Walk")")) == fault(AddonWord::Alphabet));
    CHECK(refusalOf(withId(R"("evening\\walk")")) == fault(AddonWord::Alphabet));
    CHECK(refusalOf(withId(R"("1st-walk")")) == fault(AddonWord::First));
    CHECK(refusalOf(withId(R"("game")")) == fault(AddonWord::Reserved));
    CHECK(refusalOf(withId(R"("abc")")) == std::nullopt);
    CHECK(refusalOf(withId("\"" + std::string(32, 'a') + "\"")) == std::nullopt);
}

TEST_CASE("the version of an add-on is exactly three numbers of sixteen bits",
          "[addons][package]") {
    const PackageRefusal fault{.code = AddonCode::ManifestVersion,
                               .place = 42,
                               .values = {RefusalValue::ofText("version")}};
    for (const std::string_view version :
         {"[1,0,65536]", "[65536,0,0]", "[1,-1,0]", "[]", "[1,0]", "[1,0,0,0]"}) {
        CAPTURE(version);
        CHECK(refusalOf(withVersion(version)) == fault);
    }
    CHECK(refusalOf(withVersion("[65535,65535,65535]")) == std::nullopt);
    CHECK(refusalOf(withVersion("[0,0,0]")) == std::nullopt);
}

TEST_CASE("the first fault of a version is told, also when another follows it",
          "[addons][package]") {
    const auto codeOf = [](std::string_view version) {
        const Refusal refusal = refusalOf(withVersion(version));
        return refusal.has_value() ? refusal->code : AddonCode::End;
    };
    CHECK(codeOf(R"([65536,"x",0])") == AddonCode::ManifestVersion);
    CHECK(codeOf(R"(["x",65536,0])") == AddonCode::JsonType);
    CHECK(codeOf(R"([1,0,0,"x"])") == AddonCode::ManifestVersion);
    CHECK(codeOf("[1,0,0 ]") == AddonCode::JsonWhitespace);
    CHECK(codeOf("[1,0 ]") == AddonCode::JsonWhitespace);
    CHECK(codeOf("1") == AddonCode::JsonType);
}

TEST_CASE("a level that cannot exist is unknown and one above the highest is newer",
          "[addons][package]") {
    const auto unknown = [](s64 declared) {
        return PackageRefusal{
            .code = AddonCode::ApiUnknown, .place = 56, .values = {number(declared)}};
    };
    const auto newer = [](s64 declared, s64 highest) {
        return PackageRefusal{.code = AddonCode::ApiNewer,
                              .place = 56,
                              .values = {number(declared), number(highest)}};
    };
    CHECK(refusalOf(withLevel(R"("api":0,"draft":1)")) == unknown(0));
    CHECK(refusalOf(withLevel(R"("api":-1,"draft":1)")) == unknown(-1));
    CHECK(refusalOf(withLevel(R"("api":65536,"draft":1)")) == unknown(65'536));
    CHECK(refusalOf(withLevel(R"("api":65535,"draft":1)")) == newer(65'535, 1));
    CHECK(refusalOf(withLevel(R"("api":2,"draft":1)")) == newer(2, 1));
    CHECK(refusalOf(withLevel(R"("api":3)"), twoLevels()) == newer(3, 2));
}

TEST_CASE("a newer level is told before anything that this game does not know",
          "[addons][package]") {
    const Refusal refusal = refusalOf(withLevel(R"("api":2,"flavour":1)"));
    REQUIRE(refusal.has_value());
    CHECK(refusal->code == AddonCode::ApiNewer);
}

TEST_CASE("a provisional level needs its own draft", "[addons][package]") {
    CHECK(refusalOf(withLevel(R"("api":1,"draft":2)")) == draftFault(66, 1, number(2), 1));
    CHECK(refusalOf(withLevel(R"("api":1,"draft":0)")) == draftFault(66, 1, number(0), 1));
    CHECK(refusalOf(withLevel(R"("api":1,"draft":-1)")) == draftFault(66, 1, number(-1), 1));
    CHECK(refusalOf(withLevel(R"("api":1,"draft":65537)")) == draftFault(66, 1, number(65'537), 1));
    CHECK(refusalOf(withLevel(R"("api":1)")) == draftFault(56, 1, RefusalValue{}, 1));
}

TEST_CASE("a stable level takes no draft or its last one", "[addons][package]") {
    const ManifestReading without = BuiltManifestFacade::read(withLevel(R"("api":2)"), twoLevels());
    CHECK(without.refusal == std::nullopt);
    CHECK(without.manifest.api == 2);
    CHECK(without.manifest.draft == std::nullopt);

    const ManifestReading with =
        BuiltManifestFacade::read(withLevel(R"("api":2,"draft":3)"), twoLevels());
    CHECK(with.refusal == std::nullopt);
    CHECK(with.manifest.draft == 3);

    CHECK(refusalOf(withLevel(R"("api":2,"draft":1)"), twoLevels()) ==
          draftFault(66, 2, number(1), 3));
    CHECK(refusalOf(withLevel(R"("api":1)"), twoLevels()) == draftFault(56, 1, RefusalValue{}, 1));
}

TEST_CASE("the level is decided before the key after it is judged", "[addons][package]") {
    const PackageRefusal withoutDraft = draftFault(56, 1, RefusalValue{}, 1);
    for (const std::string_view next : {R"("flavour":1)", R"("class":"shared")", R"("api":1)",
                                        R"("assets":[])", R"("author":"A")"}) {
        CAPTURE(next);
        CHECK(refusalOf(withLevel(R"("api":1,)" + std::string(next))) == withoutDraft);
    }
    CHECK(refusalOf(R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1})") ==
          withoutDraft);

    const Refusal broken = refusalOf(withLevel(R"("api":1, "draft":1)"));
    REQUIRE(broken.has_value());
    CHECK(broken->code == AddonCode::JsonWhitespace);
}

TEST_CASE("a key is judged by the level that the manifest declares", "[addons][package]") {
    const std::string head = R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":)";
    const std::string rest =
        R"("title":"T","uses":[],)"
        R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],"assets":[1]})";
    const std::string first = head + R"(1,"draft":1,)" + rest;
    CHECK(refusalOf(first, twoLevels()) ==
          PackageRefusal{.code = AddonCode::ManifestLevelKey,
                         .place = first.find(R"("assets")"),
                         .values = {RefusalValue::ofText("assets"), number(2), number(1)}});

    CHECK_THROWS_AS(BuiltManifestFacade::read(head + "2," + rest, twoLevels()), CheckedAccessError);
}

TEST_CASE("the head ends at the first key that is not its own", "[addons][package]") {
    const std::string text = withLevel(R"("api":1,"draft":1)");
    const std::vector<u8> bytes(text.begin(), text.end());
    const CheckedBytesProxy document(bytes);
    JsonShapeDecorator shape = JsonShapeDecorator::overPackageText(document);
    PackageManifest manifest;
    ManifestHeadBuilder(document, 1, ManifestKeyFlyweight::levels()).build(shape, manifest);
    REQUIRE_FALSE(shape.refusal().has_value());
    const std::optional<usize> next = shape.nextMember();
    REQUIRE(next.has_value());
    CHECK(ManifestKeyFlyweight::keyOfRow(*next) == ManifestKey::Title);
}

TEST_CASE("a head without one of its keys names the key", "[addons][package]") {
    const auto missing = [](usize place, std::string_view key) {
        return PackageRefusal{
            .code = AddonCode::ManifestMissingKey,
            .place = place,
            .values = {RefusalValue::ofText(key), RefusalValue::ofWord(AddonWord::Manifest)}};
    };
    CHECK(refusalOf("{}") == missing(1, "format"));
    CHECK(refusalOf(R"({"format":1,"version":[1,0,0]})") == missing(12, "id"));
    CHECK(refusalOf(R"({"format":1,"id":"abc","api":1})") == missing(23, "version"));
    CHECK(refusalOf(R"({"format":1,"id":"abc","version":[1,0,0],"draft":1})") ==
          missing(41, "api"));
    CHECK(refusalOf(R"({"format":1,"id":"abc","version":[1,0,0],"assets":[]})") ==
          missing(41, "api"));
}
