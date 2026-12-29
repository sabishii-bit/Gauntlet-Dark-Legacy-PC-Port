#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageClassRuleChain.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::SpecimenCatalogFactory;

namespace {

constexpr std::string_view kLook =
    R"({"kind":"specimen-look","name":"dusk","look":"local/look.json"})";
constexpr std::string_view kTable =
    R"({"kind":"specimen-table","name":"rows","table":"shared/rows.json"})";
constexpr std::string_view kMap =
    R"({"kind":"specimen-map","name":"maps","levels":{"base:G1":"shared/a.json"}})";
constexpr std::string_view kMapOfN64 =
    R"({"kind":"specimen-map","name":"maps",)"
    R"("levels":{"base:G1":"shared/a.json","n64:G1":"shared/b.json"}})";
constexpr std::string_view kLate = R"({"kind":"specimen-late","name":"late","lit":true})";
constexpr std::string_view kBeastOfN64 =
    R"(,"palette":[{"name":"token","kind":"specimen-token","ref":"base:tokens#A"},)"
    R"({"name":"beast","kind":"specimen-beast","ref":"n64:beasts#B"}])";
constexpr std::string_view kLender =
    R"(,"palette":[{"name":"thing","kind":"specimen-thing","ref":"base:things#A",)"
    R"("lender":"base:G1"}])";
constexpr std::string_view kSettings =
    R"(,"settings":[{"name":"glow","scope":"player","type":"boolean","default":true},)"
    R"({"name":"crowd","scope":"room","type":"boolean","default":true}])";
constexpr std::string_view kPlayerSetting =
    R"(,"settings":[{"name":"glow","scope":"player","type":"boolean","default":true}])";

struct Specimen {
    std::string text;
    PackagePartTable parts;
    PackageManifest manifest;

    PackageRefusal refusal(AddonCode code, std::string_view quoted) const {
        return PackageRefusal{.code = code,
                              .stage = IntakeStage::S4,
                              .part = "addon.json",
                              .place = text.find(quoted)};
    }
};

PackagePartTable tableOf(std::initializer_list<std::string_view> names) {
    PackagePartTable table{.parts = {PackagePart{.name = "addon.json"}}};
    for (const std::string_view name : names) {
        table.parts.push_back(PackagePart{
            .name = std::string(name),
            .folder = name.starts_with("local/") ? PartFolder::Local : PartFolder::Shared});
    }
    return table;
}

Specimen specimenOf(std::string_view entries, std::initializer_list<std::string_view> parts,
                    std::string_view lists = "") {
    Specimen specimen{
        .text = R"({"format":1,"id":"dusk-walk","version":[1,0,0],"api":2,"title":"Dusk",)"
                R"("expansions":["n64"],"uses":[],"provides":[)" +
                std::string(entries) + "]" + std::string(lists) + "}",
        .parts = tableOf(parts),
        .manifest = {}};
    test::ManifestReading reading = BuiltManifestFacade::read(
        specimen.text,
        {.levels = SpecimenCatalogFactory::levels(), .kinds = SpecimenCatalogFactory::catalog()},
        specimen.parts);
    REQUIRE_FALSE(reading.refusal.has_value());
    specimen.manifest = std::move(reading.manifest);
    return specimen;
}

struct Ruling {
    PackageFacts facts;
    std::optional<PackageRefusal> refusal;
};

Ruling rulingOf(const Specimen& specimen, u16 api = 2) {
    const PackageKindCatalog kinds = SpecimenCatalogFactory::catalog();
    PackageManifest manifest = specimen.manifest;
    manifest.api = api;
    Ruling ruling;
    ruling.refusal = PackageClassRuleChain(kinds).judge(manifest, specimen.parts, ruling.facts);
    return ruling;
}

} // namespace

TEST_CASE("the class, the mask and the save effect follow from the entries of a manifest",
          "[addons][package]") {
    const Ruling local = rulingOf(specimenOf(kLook, {"local/look.json"}));
    CHECK_FALSE(local.refusal.has_value());
    CHECK(local.facts == PackageFacts{.packageClass = PackageClass::Local,
                                      .kinds = u64{1} << 62,
                                      .saveEffect = SaveEffect::None,
                                      .saveEffectIsUpperBound = true});

    const Ruling mixed = rulingOf(specimenOf(std::string(kLook) + "," + std::string(kTable),
                                             {"local/look.json", "shared/rows.json"}));
    CHECK_FALSE(mixed.refusal.has_value());
    CHECK(mixed.facts == PackageFacts{.packageClass = PackageClass::Shared,
                                      .kinds = u64{3} << 62,
                                      .saveEffect = SaveEffect::Play,
                                      .saveEffectIsUpperBound = true});
}

TEST_CASE("a save effect is an upper bound when a definition was left unread, and only then",
          "[addons][package]") {
    CHECK_FALSE(rulingOf(specimenOf(kLate, {})).facts.saveEffectIsUpperBound);
    CHECK(rulingOf(specimenOf(kTable, {"shared/rows.json"})).facts.saveEffectIsUpperBound);
    CHECK(rulingOf(specimenOf(kMap, {"shared/a.json"})).facts.saveEffectIsUpperBound);
}

TEST_CASE("a local package with a part for shared entries is refused at the first such part",
          "[addons][package]") {
    Specimen specimen = specimenOf(kLook, {"local/look.json"}, kBeastOfN64);
    specimen.parts = tableOf({"local/look.json", "shared/a.json", "shared/b.json"});
    CHECK(rulingOf(specimen).refusal ==
          PackageRefusal{.code = AddonCode::ClassSharedPart,
                         .stage = IntakeStage::S4,
                         .part = "shared/a.json",
                         .values = {RefusalValue::ofText("shared/a.json")}});

    specimen = specimenOf(kTable, {"shared/rows.json"});
    CHECK_FALSE(rulingOf(specimen).refusal.has_value());
}

TEST_CASE("a local package has no palette and then no setting of the room", "[addons][package]") {
    const std::string both = std::string(kBeastOfN64) + std::string(kSettings);
    const Specimen palette = specimenOf(kLook, {"local/look.json"}, both);
    PackageRefusal refusal = palette.refusal(AddonCode::ClassSharedEntry, R"("token")");
    refusal.values = {RefusalValue::ofText("palette"), RefusalValue::ofText("token")};
    CHECK(rulingOf(palette).refusal == refusal);

    const Specimen settings = specimenOf(kLook, {"local/look.json"}, kSettings);
    refusal = settings.refusal(AddonCode::ClassSharedEntry, R"("crowd")");
    refusal.values = {RefusalValue::ofText("settings"), RefusalValue::ofText("crowd")};
    CHECK(rulingOf(settings).refusal == refusal);

    CHECK_FALSE(
        rulingOf(specimenOf(kLook, {"local/look.json"}, kPlayerSetting)).refusal.has_value());
    CHECK_FALSE(rulingOf(specimenOf(kTable, {"shared/rows.json"}, both)).refusal.has_value());
}

TEST_CASE("a shared package names no content of an expansion below the second level",
          "[addons][package]") {
    const Specimen palette = specimenOf(kLate, {}, kBeastOfN64);
    CHECK_FALSE(rulingOf(palette).refusal.has_value());
    PackageRefusal refusal = palette.refusal(AddonCode::ExpansionShared, R"("n64:beasts#B")");
    refusal.values = {RefusalValue::ofText("beast"), RefusalValue::ofText("n64"),
                      RefusalValue::ofInteger(1)};
    CHECK(rulingOf(palette, 1).refusal == refusal);

    Specimen lender = specimenOf(kLate, {}, kLender);
    CHECK_FALSE(rulingOf(lender, 1).refusal.has_value());
    refusal = lender.refusal(AddonCode::ExpansionShared, R"("n64")");
    lender.manifest.palette.at(0).lender->source = {
        .place = static_cast<u32>(*refusal.place) + 1, .length = 3, .characters = 3};
    CHECK_FALSE(rulingOf(lender).refusal.has_value());
    refusal.values = {RefusalValue::ofText("thing"), RefusalValue::ofText("n64"),
                      RefusalValue::ofInteger(1)};
    CHECK(rulingOf(lender, 1).refusal == refusal);

    const Specimen level = specimenOf(kMapOfN64, {"shared/a.json", "shared/b.json"}, kBeastOfN64);
    CHECK_FALSE(rulingOf(level).refusal.has_value());
    refusal = level.refusal(AddonCode::ExpansionShared, R"("n64:G1")");
    refusal.values = {RefusalValue::ofText("maps"), RefusalValue::ofText("n64"),
                      RefusalValue::ofInteger(1)};
    CHECK(rulingOf(level, 1).refusal == refusal);

    CHECK_FALSE(rulingOf(specimenOf(kMap, {"shared/a.json"}), 1).refusal.has_value());
}

TEST_CASE("an entry whose kind stands in no row stops the ruling", "[addons][package]") {
    Specimen specimen = specimenOf(kLate, {});
    specimen.manifest.provided.at(0).kind = 7;
    CHECK_THROWS_AS(rulingOf(specimen), CheckedAccessError);
}
