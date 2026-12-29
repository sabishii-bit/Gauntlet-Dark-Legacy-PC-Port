#include <format>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/packing/FolderCheckFacade.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/packing/ToldFindingAdapter.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::HostileFolderBuilder;

namespace {

constexpr usize kFolderVectors = 15;
constexpr std::string_view kDefinition = R"({"format":1,"shade":"dark"})";
constexpr std::string_view kNamedPart = R"("local/a.json")";

struct FolderVector {
    std::string_view name;
    bool (*build)(HostileFolderBuilder& folder, HostileFolderBuilder& outside);
    std::vector<std::string> told;
};

std::string manifestThatNames(std::string_view part, std::string_view version = "[1,0,0]") {
    return std::format(R"({{"format":1,"id":"hostile","version":{},"api":2,"title":"Hostile",)"
                       R"("uses":[],"provides":[{{"kind":"specimen-look","name":"look",)"
                       R"("look":"{}"}}]}})",
                       version, part);
}

std::string soundManifest() {
    return manifestThatNames("local/a.json");
}

HostileFolderBuilder& soundIn(HostileFolderBuilder& folder) {
    return folder.file("addon.json", soundManifest()).file("local/a.json", kDefinition);
}

std::string atThePart(std::string_view told, usize offset = 0) {
    return std::format("walk/addon.json:1:{} {}", soundManifest().find(kNamedPart) + 1 + offset,
                       told);
}

template <const std::string_view& Part>
bool onlyNamed(HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
    folder.file("addon.json", manifestThatNames(Part));
    return true;
}

constexpr std::string_view kDeviceName = "local/con.json";
constexpr std::string_view kDotSegment = "local/a./b.json";
constexpr std::string_view kOutsideName = "local/../../x.json";

std::vector<FolderVector> foldersOfHostileFiles() {
    return {
        {.name = "folder/link-to-outside",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& outside) {
                 folder.file("addon.json", soundManifest());
                 outside.file("a.json", kDefinition);
                 return folder.symbolicLink("local/a.json", outside.path() / "a.json");
             },
         .told = {"walk/local/a.json:0:0 pack.link path=local/a.json"}},
        {.name = "folder/linked-folder",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& outside) {
                 folder.file("addon.json", soundManifest());
                 outside.file("a.json", kDefinition);
                 REQUIRE(folder.linkedFolder("local", outside.path()));
                 return true;
             },
         .told = {"walk/local:0:0 pack.link path=local"}},
        {.name = "folder/other-case",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 folder.file("addon.json", soundManifest()).file("local/A.json", kDefinition);
                 return true;
             },
         .told = {"walk/local/A.json:0:0 pack.name-case path=local/A.json"}},
        {.name = "folder/forgotten-file",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 soundIn(folder).file("local/b.json", kDefinition);
                 return true;
             },
         .told = {"walk/local/b.json:0:0 pack.unnamed-file path=local/b.json"}},
        {.name = "folder/name-with-line-feed",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 return soundIn(folder).fileOfRawName("local", "a\n-:0:0 note check.accepted.json");
             },
         .told = {"walk/local/a%0A-:0:0%20note%20check.accepted.json:0:0 pack.unnamed-file "
                  "path=local/a%0A-:0:0%20note%20check.accepted.json"}},
        {.name = "folder/name-not-utf8",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 return soundIn(folder).fileOfRawName("local", "a\xFF.json");
             },
         .told = {"walk/local/a%FF.json:0:0 pack.unnamed-file path=local/a%FF.json"}},
        {.name = "folder/5000-files",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 soundIn(folder).emptyFiles(5'000);
                 return true;
             },
         .told = {"walk:0:0 pack.too-many-files found=4097"}},
        {.name = "folder/no-manifest",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 folder.file("local/a.json", kDefinition);
                 return true;
             },
         .told = {"walk:0:0 pack.no-manifest"}},
    };
}

std::vector<FolderVector> foldersOfHostileManifests() {
    return {
        {.name = "folder/device-name",
         .build = &onlyNamed<kDeviceName>,
         .told = {atThePart("pack.unportable-name path=local/con.json reason=device")}},
        {.name = "folder/dot-segment",
         .build = &onlyNamed<kDotSegment>,
         .told = {atThePart("pack.unportable-name path=local/a./b.json reason=dot")}},
        {.name = "folder/manifest-names-outside",
         .build = &onlyNamed<kOutsideName>,
         .told = {atThePart("name.segment at=6", 7)}},
        {.name = "folder/manifest-bom",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 soundIn(folder).file("addon.json", "\xEF\xBB\xBF" + soundManifest());
                 return true;
             },
         .told = {"walk/addon.json:1:1 pack.text path=addon.json offset=0 reason=mark"}},
        {.name = "folder/manifest-lone-cr",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 soundIn(folder).file("addon.json", soundManifest().insert(1, "\r"));
                 return true;
             },
         .told = {"walk/addon.json:1:2 pack.text path=addon.json offset=1 reason=cr"}},
        {.name = "folder/negative-zero",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 soundIn(folder).file("addon.json",
                                      manifestThatNames("local/a.json", "[1,0,-0.0]"));
                 return true;
             },
         .told = {"walk/addon.json:1:43 json.number reason=negative-zero"}},
        {.name = "folder/manifest-131073",
         .build =
             [](HostileFolderBuilder& folder, HostileFolderBuilder& /*outside*/) {
                 std::string manifest = soundManifest();
                 manifest.resize(PackageLimits::kMostManifestSourceBytes + 1, ' ');
                 soundIn(folder).file("addon.json", manifest);
                 return true;
             },
         .told = {"walk/addon.json:0:0 pack.source-size path=addon.json size=131073 "
                  "limit=131072"}},
    };
}

std::vector<std::string> toldOf(const HostileFolderBuilder& folder) {
    const test::ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels(),
                                      .kinds = test::SpecimenCatalogFactory::catalog()};
    const PackageKindCatalog kinds = test::BuiltManifestFacade::kindsOf(tables);
    const FolderPackResult result = FolderCheckFacade::check(
        {.folder = folder.path(),
         .folderPath = "walk",
         .tables = test::BuiltManifestFacade::intakeTables(tables, kinds)});
    CHECK((result.accepted == nullptr) == !result.findings.empty());
    return test::ToldFindingAdapter::told(result.findings);
}

} // namespace

TEST_CASE("the folder that the hostile folders change is sound", "[addons][packing][corpus]") {
    HostileFolderBuilder folder("corpus-sound");
    CHECK(toldOf(soundIn(folder)).empty());
}

TEST_CASE("each hostile folder gives its whole list of findings, twice alike",
          "[addons][packing][corpus]") {
    std::vector<FolderVector> vectors = foldersOfHostileFiles();
    for (const FolderVector& vector : foldersOfHostileManifests()) {
        vectors.push_back(vector);
    }
    REQUIRE(vectors.size() == kFolderVectors);
    for (const FolderVector& vector : vectors) {
        SECTION(std::string(vector.name)) {
            HostileFolderBuilder outside("corpus-outside");
            HostileFolderBuilder folder("corpus-folder");
            if (!vector.build(folder, outside)) {
                SKIP("this system cannot hold the folder of " << vector.name);
            }
            CHECK(toldOf(folder) == vector.told);
            CHECK(toldOf(folder) == vector.told);
        }
    }
}
