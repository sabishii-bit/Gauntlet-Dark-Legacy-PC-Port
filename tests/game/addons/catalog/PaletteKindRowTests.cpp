#include <array>
#include <optional>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/PaletteKindRow.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::GameTablesFactory;
using test::ManifestReading;

constexpr std::string_view kExpansions = R"("expansions":["dc","n64"],)";

struct PaletteSample {
    std::string_view kind;
    std::string_view scope;
    std::string_view object;
    LenderRule lender = LenderRule::Optional;
};

constexpr std::array kSamples{
    PaletteSample{.kind = "enemy", .scope = "enemies", .object = "GRU"},
    PaletteSample{
        .kind = "item", .scope = "items", .object = "MEAT", .lender = LenderRule::Refused},
    PaletteSample{.kind = "generator", .scope = "generators", .object = "SPECIAL"},
    PaletteSample{.kind = "great-one", .scope = "great-ones", .object = "GOLEM"},
    PaletteSample{
        .kind = "object", .scope = "objects", .object = "ROCK", .lender = LenderRule::Required},
};

std::string referenceOf(const PaletteSample& sample, std::string_view source = "base") {
    return std::string(source) + ":" + std::string(sample.scope) + "#" + std::string(sample.object);
}

ManifestReading read(std::string_view kind, std::string_view reference, std::string_view lender,
                     std::string_view expansions = "") {
    std::string manifest =
        R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A",)";
    manifest += expansions;
    manifest += R"("uses":[],"provides":[{"kind":"room-preset","name":"a","auto-aim":true}],)";
    manifest += R"("palette":[{"name":"thing","kind":")" + std::string(kind) + R"(","ref":")" +
                std::string(reference) + "\"";
    if (!lender.empty()) {
        manifest += R"(,"lender":")" + std::string(lender) + "\"";
    }
    manifest += "}]}";
    return BuiltManifestFacade::read(
        manifest, GameTablesFactory::create(),
        PackagePartTable{.parts = {PackagePart{.name = "addon.json"}}});
}

std::string_view lenderFor(const PaletteSample& sample) {
    return sample.lender == LenderRule::Required ? "base:G1" : "";
}

bool isRefusedWith(const ManifestReading& reading, AddonCode code, const RefusalValue& value) {
    return reading.refusal.has_value() && reading.refusal->code == code &&
           reading.refusal->values.at(1) == value;
}

} // namespace

TEST_CASE("each palette kind of the game is read from its own scope", "[addons][catalog]") {
    REQUIRE(game::kPaletteKindRows.size() == kSamples.size());
    u8 place = 0;
    for (const PaletteSample& sample : kSamples) {
        CAPTURE(sample.kind);
        CHECK(game::kPaletteKindRows.at(place).name == sample.kind);
        const ManifestReading reading = read(sample.kind, referenceOf(sample), lenderFor(sample));
        REQUIRE(reading.refusal == std::nullopt);
        REQUIRE(reading.manifest.paletteCount == 1);
        const PaletteEntry& entry = reading.manifest.palette.at(0);
        CHECK(entry.kind == place);
        CHECK(reading.characters(entry.reference.scope) == sample.scope);
        CHECK(reading.characters(entry.reference.object) == sample.object);
        ++place;
    }
}

TEST_CASE("each palette kind of the game has a name in the program that stands for its row",
          "[addons][catalog]") {
    using enum game::GamePaletteKind;
    const auto wordOf = [](game::GamePaletteKind kind) {
        return game::kPaletteKindRows.at(static_cast<usize>(kind)).name;
    };
    CHECK(wordOf(Enemy) == "enemy");
    CHECK(wordOf(Item) == "item");
    CHECK(wordOf(Generator) == "generator");
    CHECK(wordOf(GreatOne) == "great-one");
    CHECK(wordOf(Object) == "object");
}

TEST_CASE("an item has no lender, an object needs one and the others may have one",
          "[addons][catalog]") {
    const RefusalValue refused = RefusalValue::ofWord(AddonWord::Refused);
    const RefusalValue missing = RefusalValue::ofWord(AddonWord::Missing);
    for (const PaletteSample& sample : kSamples) {
        CAPTURE(sample.kind);
        const ManifestReading lent = read(sample.kind, referenceOf(sample), "base:G1");
        const ManifestReading unlent = read(sample.kind, referenceOf(sample), "");
        if (sample.lender == LenderRule::Refused) {
            CHECK(isRefusedWith(lent, AddonCode::PaletteLender, refused));
        } else {
            CHECK(lent.refusal == std::nullopt);
        }
        if (sample.lender == LenderRule::Required) {
            CHECK(isRefusedWith(unlent, AddonCode::PaletteLender, missing));
        } else {
            CHECK(unlent.refusal == std::nullopt);
        }
    }
}

TEST_CASE("no palette kind of the game takes the content of an expansion or of another scope",
          "[addons][catalog]") {
    for (const PaletteSample& sample : kSamples) {
        for (const std::string_view source : {"n64", "dc"}) {
            CAPTURE(sample.kind, source);
            CHECK(isRefusedWith(
                read(sample.kind, referenceOf(sample, source), lenderFor(sample), kExpansions),
                AddonCode::PaletteRef, RefusalValue::ofInteger(0)));
        }
        for (const PaletteSample& other : kSamples) {
            CAPTURE(sample.kind, other.scope);
            const ManifestReading reading =
                read(sample.kind, referenceOf(other), lenderFor(sample));
            CHECK(reading.refusal.has_value() == (other.kind != sample.kind));
        }
    }
}
