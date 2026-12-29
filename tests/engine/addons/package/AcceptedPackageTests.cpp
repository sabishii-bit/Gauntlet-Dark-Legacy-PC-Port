#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::SpecimenCatalogFactory;

namespace {

constexpr std::string_view kTwoMaps =
    R"({"format":1,"id":"two-maps","version":[1,0,0],"api":1,"draft":1,"title":"Two Maps",)"
    R"("uses":[],"provides":[{"kind":"specimen-table","name":"rows","table":"shared/rows.json"},)"
    R"({"kind":"specimen-map","name":"maps",)"
    R"("levels":{"base:G1":"shared/a.json","base:G2":"shared/b.json"}}]})";
constexpr u64 kMapBit = u64{1} << 61;
constexpr u64 kUnshippedBit = u64{1} << 59;
constexpr u64 kNoKindBit = u64{1} << 5;
constexpr u64 kLookBit = u64{1} << 62;

std::vector<u8> twoMaps() {
    return test::HostilePackageBuilder()
        .part("addon.json", kTwoMaps)
        .part("shared/a.json", "{}")
        .part("shared/b.json", "{}")
        .part("shared/rows.json", std::string(100'000, ' '))
        .build()
        .bytes;
}

test::ManifestTables specimenTables(IntakeDepth depth) {
    return {.levels = SpecimenCatalogFactory::levels(),
            .kinds = SpecimenCatalogFactory::catalog(),
            .depth = depth};
}

struct BrokenPromise {
    std::string_view name;
    std::function<void(AcceptedPackage&)> apply;
};

std::vector<BrokenPromise> partPromises() {
    return {
        {"no part", [](AcceptedPackage& it) { it.parts.parts.clear(); }},
        {"another first part", [](AcceptedPackage& it) { it.parts.parts[0].name = "eddon.json"; }},
        {"a gap before the first part", [](AcceptedPackage& it) { ++it.parts.parts[0].place; }},
        {"a gap between two parts", [](AcceptedPackage& it) { ++it.parts.parts[2].place; }},
        {"an empty part",
         [](AcceptedPackage& it) {
             it.parts.parts[1].bytes += it.parts.parts[2].bytes;
             it.parts.parts[2].place += it.parts.parts[2].bytes;
             it.parts.parts[2].bytes = 0;
         }},
        {"a last part that ends early", [](AcceptedPackage& it) { --it.parts.parts[3].bytes; }},
        {"a chunk hash too few",
         [](AcceptedPackage& it) { it.identity.chunkTable.hashes.resize(32); }},
        {"a chunk hash too many",
         [](AcceptedPackage& it) { it.identity.chunkTable.hashes.resize(96); }},
    };
}

void nameOneMore(AcceptedPackage& package, u16 part) {
    PackageManifest& manifest = package.manifest;
    LevelPart& added = manifest.levelParts.at(manifest.levelPartCount);
    added = manifest.levelParts[0];
    added.part = part;
    ++manifest.levelPartCount;
}

std::vector<BrokenPromise> manifestPromises() {
    return {
        {"a list above its limit", [](AcceptedPackage& it) { it.manifest.paletteCount = 65; }},
        {"an entry of no kind", [](AcceptedPackage& it) { it.manifest.provided[0].kind = 5; }},
        {"a part that no entry names",
         [](AcceptedPackage& it) { it.manifest.provided[0].values[0].given = false; }},
        {"a part that no level names", [](AcceptedPackage& it) { --it.manifest.levelPartCount; }},
        {"a part named twice", [](AcceptedPackage& it) { nameOneMore(it, 3); }},
        {"a level that names the manifest", [](AcceptedPackage& it) { nameOneMore(it, 0); }},
        {"a level that names a part outside the table",
         [](AcceptedPackage& it) { nameOneMore(it, 4); }},
        {"an entry that names a part outside the table",
         [](AcceptedPackage& it) { it.manifest.provided[0].values[0].number = 4; }},
    };
}

std::vector<BrokenPromise> factPromises() {
    return {
        {"no kind", [](AcceptedPackage& it) { it.facts = {}; }},
        {"a kind outside the table", [](AcceptedPackage& it) { it.facts.kinds |= kNoKindBit; }},
        {"a closed kind", [](AcceptedPackage& it) { it.facts.kinds |= kUnshippedBit; }},
        {"a class below its kinds",
         [](AcceptedPackage& it) { it.facts.packageClass = PackageClass::Local; }},
        {"a class above its kinds",
         [](AcceptedPackage& it) {
             it.facts.kinds = kLookBit;
             it.facts.saveEffect = SaveEffect::None;
         }},
        {"an effect above its kinds",
         [](AcceptedPackage& it) { it.facts.saveEffect = SaveEffect::More; }},
        {"revision 0", [](AcceptedPackage& it) { it.intakeRevision = 0; }},
        {"a bound that is said to be exact",
         [](AcceptedPackage& it) { it.facts.saveEffectIsUpperBound = false; }},
        {"a definition that this depth does not read",
         [](AcceptedPackage& it) { it.definitions.push_back({.part = 1}); }},
        {"another id", [](AcceptedPackage& it) { it.identity.id.bytes[31] ^= 1U; }},
    };
}

} // namespace

TEST_CASE("an accepted package keeps every promise, and each one can be broken alone",
          "[addons][package]") {
    const std::vector<u8> bytes = twoMaps();
    const PackageKindCatalog kinds = SpecimenCatalogFactory::catalog();
    const IntakeResult result =
        BuiltManifestFacade::intakeOf(bytes, specimenTables(IntakeDepth::Manifest));
    REQUIRE(result.accepted.has_value());
    const AcceptedPackage& sound = *result.accepted;
    const std::optional<PackageId> own = sound.identity.id;
    CHECK(sound.keepsItsPromises(kinds, bytes.size(), IntakeDepth::Manifest, own));

    for (const std::vector<BrokenPromise>& promises :
         {partPromises(), manifestPromises(), factPromises()}) {
        for (const BrokenPromise& promise : promises) {
            CAPTURE(promise.name);
            AcceptedPackage broken = sound;
            promise.apply(broken);
            CHECK_FALSE(broken.keepsItsPromises(kinds, bytes.size(), IntakeDepth::Manifest, own));
        }
    }
}

TEST_CASE("an accepted package keeps its promises for one file length and any smaller claim",
          "[addons][package]") {
    const std::vector<u8> bytes = twoMaps();
    const PackageKindCatalog kinds = SpecimenCatalogFactory::catalog();
    IntakeResult result =
        BuiltManifestFacade::intakeOf(bytes, specimenTables(IntakeDepth::Manifest));
    REQUIRE(result.accepted.has_value());
    AcceptedPackage& package = *result.accepted;
    CHECK(package.keepsItsPromises(kinds, bytes.size(), IntakeDepth::Manifest, std::nullopt));
    CHECK_FALSE(
        package.keepsItsPromises(kinds, bytes.size() - 1, IntakeDepth::Manifest, std::nullopt));
    CHECK_FALSE(
        package.keepsItsPromises(kinds, bytes.size() + 1, IntakeDepth::Manifest, std::nullopt));

    package.facts.saveEffect = SaveEffect::None;
    CHECK(package.keepsItsPromises(kinds, bytes.size(), IntakeDepth::Manifest, std::nullopt));
    package.facts.kinds |= kMapBit;
    CHECK(package.keepsItsPromises(kinds, bytes.size(), IntakeDepth::Manifest, std::nullopt));
}

TEST_CASE("a package that was read deeper holds each of its definitions once and in order",
          "[addons][package]") {
    const std::vector<u8> bytes =
        test::HostilePackageBuilder()
            .part("addon.json", kTwoMaps)
            .part("shared/a.json", R"({"format":1})")
            .part("shared/b.json", R"({"format":1})")
            .part("shared/rows.json", R"({"format":1,"rows":[{"id":"one"}]})")
            .build()
            .bytes;
    const PackageKindCatalog kinds = SpecimenCatalogFactory::catalog();
    const std::vector<BrokenPromise> promises{
        {"no definition", [](AcceptedPackage& it) { it.definitions.clear(); }},
        {"a definition too few", [](AcceptedPackage& it) { it.definitions.pop_back(); }},
        {"a definition too many",
         [](AcceptedPackage& it) { it.definitions.push_back({.part = 4}); }},
        {"two definitions in another order",
         [](AcceptedPackage& it) { std::swap(it.definitions[0], it.definitions[1]); }},
        {"an effect that is only a bound",
         [](AcceptedPackage& it) { it.facts.saveEffectIsUpperBound = true; }},
    };
    for (const IntakeDepth depth : {IntakeDepth::Definitions, IntakeDepth::Full}) {
        const IntakeResult result = BuiltManifestFacade::intakeOf(bytes, specimenTables(depth));
        REQUIRE(result.accepted.has_value());
        const AcceptedPackage& sound = *result.accepted;
        CHECK(sound.definitions.size() == 3);
        CHECK(sound.keepsItsPromises(kinds, bytes.size(), depth, std::nullopt));
        CHECK_FALSE(
            sound.keepsItsPromises(kinds, bytes.size(), IntakeDepth::Manifest, std::nullopt));
        for (const BrokenPromise& promise : promises) {
            CAPTURE(promise.name);
            AcceptedPackage broken = sound;
            promise.apply(broken);
            CHECK_FALSE(broken.keepsItsPromises(kinds, bytes.size(), depth, std::nullopt));
        }
    }
}

TEST_CASE("a package of 4,097 chunks or of 257 parts breaks the promises", "[addons][package]") {
    const std::vector<u8> bytes = twoMaps();
    const PackageKindCatalog kinds = SpecimenCatalogFactory::catalog();
    const IntakeResult result =
        BuiltManifestFacade::intakeOf(bytes, specimenTables(IntakeDepth::Manifest));
    REQUIRE(result.accepted.has_value());

    constexpr u64 kMostFileBytes = 268'435'456;
    AcceptedPackage large = *result.accepted;
    large.parts.parts[3].bytes += static_cast<u32>(kMostFileBytes - bytes.size());
    large.identity.chunkTable.hashes.resize(usize{4'096} * 32);
    CHECK(large.keepsItsPromises(kinds, kMostFileBytes, IntakeDepth::Manifest, std::nullopt));
    ++large.parts.parts[3].bytes;
    large.identity.chunkTable.hashes.resize(usize{4'097} * 32);
    CHECK_FALSE(
        large.keepsItsPromises(kinds, kMostFileBytes + 1, IntakeDepth::Manifest, std::nullopt));

    AcceptedPackage crowded = *result.accepted;
    crowded.parts.parts.assign(257, PackagePart{.name = "addon.json", .bytes = 1});
    u64 end = 16 + 257 * 15;
    for (PackagePart& part : crowded.parts.parts) {
        part.place = end;
        ++end;
    }
    crowded.identity.chunkTable.hashes.resize(32);
    crowded.manifest.levelPartCount = 0;
    for (u16 part = 1; part <= 255; ++part) {
        nameOneMore(crowded, part);
    }
    crowded.manifest.provided[0].values[0].number = 256;
    CHECK_FALSE(crowded.keepsItsPromises(kinds, end, IntakeDepth::Manifest, std::nullopt));
}
