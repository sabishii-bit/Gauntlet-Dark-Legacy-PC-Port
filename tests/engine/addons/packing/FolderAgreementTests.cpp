#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/packing/FolderCheckFacade.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::ManifestTables;

namespace {

constexpr std::string_view kManifest =
    R"({"format":1,"id":"agreed","version":[1,0,0],"api":1,"draft":1,"title":"Agreed","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/a.json"},)"
    R"({"kind":"stage-list","name":"others","list":"shared/b.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","min":1,"max":4,"default":2}]})";
constexpr std::string_view kDefinition =
    R"({"format":1,"levels":{"base:G1":[{"id":"a","what":"walker","point":[0,0,0]}]}})";
constexpr std::string_view kSharedLook =
    R"({"format":1,"id":"look","version":[1,0,0],"api":2,"title":"Look","uses":[],)"
    R"("provides":[{"kind":"specimen-look","name":"look","look":"local/a.json"}],)"
    R"("palette":[{"name":"wolf","kind":"specimen-beast","ref":"base:beasts#WOLF"}]})";

constexpr std::string_view kManifestName = "addon.json";
constexpr std::string_view kFirstName = "shared/a.json";
constexpr std::string_view kSecondName = "shared/b.json";

struct Change {
    std::string_view part;
    std::string_view sound;
    std::string_view hostile;
};

struct AgreementCase {
    std::string_view name;
    AddonCode code = AddonCode::End;
    std::vector<Change> changes;
    bool hasFirstDefinition = true;
};

struct NamedText {
    std::string_view name;
    std::string text;
};

NamedText changedPart(std::string_view name, std::string_view text,
                      std::span<const Change> changes) {
    NamedText part{name, std::string(text)};
    for (const Change& change : changes) {
        if (change.part == name) {
            const usize at = part.text.find(change.sound);
            REQUIRE(at != std::string::npos);
            part.text.replace(at, change.sound.size(), change.hostile);
        }
    }
    return part;
}

constexpr Change kBadReference{kManifestName, "#GRU", "#gru"};
constexpr Change kBadId{kManifestName, R"("agreed")", R"("Agreed")"};
constexpr Change kLongPartName{kManifestName, "shared/a.json",
                               "shared/a-name-of-more-than-32-characters.json"};
constexpr Change kLaterFirst{kFirstName, R"("format":1)", R"("format":2)"};
constexpr Change kLaterSecond{kSecondName, R"("format":1)", R"("format":2)"};
constexpr Change kBadEntry{kSecondName, R"("id":"a")", R"("id":"A")"};

std::vector<AgreementCase> faultsOfTheManifest() {
    return {
        {"format", AddonCode::ManifestFormat, {{kManifestName, R"("format":1)", R"("format":2)"}}},
        {"level", AddonCode::ApiNewer, {{kManifestName, R"("api":1)", R"("api":2)"}}},
        {"title and id", AddonCode::ManifestId, {{kManifestName, "Agreed", ""}, kBadId}},
        {"version", AddonCode::ManifestVersion, {{kManifestName, "[1,0,0]", "[1,0,65536]"}}},
        {"missing key", AddonCode::ManifestMissingKey, {{kManifestName, R"("uses":[],)", ""}}},
        {"unknown key", AddonCode::ManifestUnknownKey, {{kManifestName, "title", "titel"}}},
        {"unknown kind", AddonCode::KindUnknown, {{kManifestName, "stage-list", "stage-lits"}}},
        {"palette", AddonCode::PaletteRef, {kBadReference}},
        {"setting",
         AddonCode::SettingBounds,
         {{kManifestName, R"("default":2)", R"("default":9)"}}},
        {"missing part", AddonCode::ManifestPartMissing, {}, false},
        {"missing part with a long name", AddonCode::ManifestPartMissing, {kLongPartName}, false},
        {"missing part and palette", AddonCode::ManifestPartMissing, {kBadReference}, false},
        {"missing part and id", AddonCode::ManifestId, {kBadId}, false},
        {"palette and definition", AddonCode::PaletteRef, {kBadReference, kLaterFirst}},
    };
}

std::vector<AgreementCase> faultsOfTheDefinitions() {
    return {
        {"format", AddonCode::DefinitionFormat, {kLaterFirst}},
        {"field", AddonCode::DefinitionField, {kBadEntry}},
        {"text", AddonCode::JsonTrailing, {{kSecondName, "]}}", "]}}]"}}},
        {"both definitions", AddonCode::DefinitionFormat, {kBadEntry, kLaterFirst}},
        {"unknown name",
         AddonCode::DefinitionPalette,
         {{kSecondName, R"("walker")", R"("ghost")"}}},
        {"unknown name before another fault",
         AddonCode::DefinitionFormat,
         {{kFirstName, R"("walker")", R"("ghost")"}, kLaterSecond}},
    };
}

FolderPackResult checkedAsFolder(std::span<const NamedText> parts, const ManifestTables& tables) {
    test::HostileFolderBuilder folder("agreement");
    for (const NamedText& part : parts) {
        folder.file(part.name, part.text);
    }
    const PackageKindCatalog kinds = BuiltManifestFacade::kindsOf(tables);
    return FolderCheckFacade::check({.folder = folder.path(),
                                     .folderPath = FileNameTextAdapter::fromBytes("walk"),
                                     .tables = BuiltManifestFacade::intakeTables(tables, kinds)});
}

std::optional<PackageRefusal> refusedAsPackage(std::span<const NamedText> parts,
                                               const ManifestTables& tables) {
    test::HostilePackageBuilder builder;
    for (const NamedText& part : parts) {
        builder.part(part.name, part.text);
    }
    return BuiltManifestFacade::intakeOf(builder.build().bytes, tables).refusal;
}

void checkThatBothAgree(std::span<const NamedText> parts, AddonCode code,
                        const ManifestTables& tables) {
    const std::optional<PackageRefusal> refusal = refusedAsPackage(parts, tables);
    REQUIRE(refusal.has_value());
    const Finding ofPackage =
        FindingPlaceAdapter::inPackage(FileNameTextAdapter::fromBytes("walk.gwad"), *refusal);
    CHECK(ofPackage.code == code);
    const FolderPackResult folder = checkedAsFolder(parts, tables);
    CHECK(folder.accepted == nullptr);
    REQUIRE_FALSE(folder.findings.empty());
    CHECK(folder.findings.front().code == ofPackage.code);
    CHECK(folder.findings.front().values == ofPackage.values);
}

std::vector<NamedText> partsOf(const AgreementCase& given) {
    std::vector<NamedText> parts{changedPart(kManifestName, kManifest, given.changes)};
    if (given.hasFirstDefinition) {
        parts.push_back(changedPart(kFirstName, kDefinition, given.changes));
    }
    parts.push_back(changedPart(kSecondName, kDefinition, given.changes));
    return parts;
}

} // namespace

TEST_CASE("a folder's first error is the refusal of the package with the same parts",
          "[addons][packing][agreement]") {
    std::vector<AgreementCase> cases = faultsOfTheManifest();
    for (const AgreementCase& given : faultsOfTheDefinitions()) {
        cases.push_back(given);
    }
    for (const AgreementCase& given : cases) {
        CAPTURE(given.name);
        checkThatBothAgree(partsOf(given), given.code, test::GameTablesFactory::create());
    }
}

TEST_CASE("a folder whose class is at fault is refused for it as its package is",
          "[addons][packing][agreement]") {
    const std::vector<NamedText> parts{{kManifestName, std::string(kSharedLook)},
                                       {"local/a.json", R"({"format":1,"shade":"grey"})"}};
    checkThatBothAgree(parts, AddonCode::ClassSharedEntry,
                       {.levels = test::SpecimenCatalogFactory::levels(),
                        .kinds = test::SpecimenCatalogFactory::catalog()});
}

TEST_CASE("a folder has no error exactly when its package is accepted, as the same package",
          "[addons][packing][agreement]") {
    const std::vector<NamedText> parts = partsOf({"sound", AddonCode::End, {}});
    const ManifestTables tables = test::GameTablesFactory::create();
    test::HostilePackageBuilder builder;
    for (const NamedText& part : parts) {
        builder.part(part.name, part.text);
    }
    const std::vector<u8> bytes = builder.build().bytes;
    const IntakeResult package = BuiltManifestFacade::intakeOf(bytes, tables);
    const FolderPackResult folder = checkedAsFolder(parts, tables);
    CHECK_FALSE(package.refusal.has_value());
    CHECK(folder.findings.empty());
    CHECK(folder.image == bytes);
    REQUIRE(package.accepted.has_value());
    REQUIRE(folder.accepted != nullptr);
    CHECK(folder.accepted->identity.id == package.accepted->identity.id);
}
