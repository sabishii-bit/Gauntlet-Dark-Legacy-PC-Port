#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/packing/PartSourceRuleChain.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

constexpr usize kFolderVectors = 10;
constexpr FindingPlace kNamedAt{.line = 9, .column = 40};

struct FolderVector {
    std::string_view name;
    bool (*build)(test::HostileFolderBuilder& folder, test::HostileFolderBuilder& outside);
    std::vector<std::string> parts;
    std::vector<Finding> findings;
};

RefusalValue integer(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

RefusalValue word(AddonWord value) {
    return RefusalValue{.form = RefusalValueForm::Word, .word = value};
}

RefusalValue text(std::string_view value) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = std::string(value)};
}

Finding onFile(AddonCode code, std::string_view name) {
    return Finding{.path = "walk/" + std::string(name), .code = code, .values = {text(name)}};
}

Finding unportable(std::string_view name, AddonWord reason) {
    return Finding{.path = "walk/addon.json",
                   .place = kNamedAt,
                   .code = AddonCode::PackUnportableName,
                   .values = {text(name), word(reason)}};
}

bool onlyAManifest(test::HostileFolderBuilder& folder, test::HostileFolderBuilder& /*outside*/) {
    folder.file("addon.json");
    return true;
}

std::vector<FolderVector> folderVectors() {
    return {
        {.name = "folder/link-to-outside",
         .build =
             [](test::HostileFolderBuilder& folder, test::HostileFolderBuilder& outside) {
                 folder.file("addon.json");
                 outside.file("a.json");
                 return folder.symbolicLink("local/a.json", outside.path() / "a.json");
             },
         .parts = {"local/a.json"},
         .findings = {onFile(AddonCode::PackLink, "local/a.json")}},
        {.name = "folder/linked-folder",
         .build =
             [](test::HostileFolderBuilder& folder, test::HostileFolderBuilder& outside) {
                 folder.file("addon.json");
                 outside.file("a.json");
                 REQUIRE(folder.linkedFolder("local", outside.path()));
                 return true;
             },
         .parts = {"local/a.json"},
         .findings = {onFile(AddonCode::PackLink, "local")}},
        {.name = "folder/other-case",
         .build =
             [](test::HostileFolderBuilder& folder, test::HostileFolderBuilder& /*outside*/) {
                 folder.file("addon.json").file("local/A.json");
                 return true;
             },
         .parts = {"local/a.json"},
         .findings = {onFile(AddonCode::PackNameCase, "local/A.json")}},
        {.name = "folder/device-name",
         .build = onlyAManifest,
         .parts = {"local/con.json"},
         .findings = {unportable("local/con.json", AddonWord::Device)}},
        {.name = "folder/dot-segment",
         .build = onlyAManifest,
         .parts = {"local/a./b.json"},
         .findings = {unportable("local/a./b.json", AddonWord::Dot)}},
        {.name = "folder/forgotten-file",
         .build =
             [](test::HostileFolderBuilder& folder, test::HostileFolderBuilder& /*outside*/) {
                 folder.file("addon.json").file("local/b.png");
                 return true;
             },
         .parts = {},
         .findings = {onFile(AddonCode::PackUnnamedFile, "local/b.png")}},
        {.name = "folder/name-with-line-feed",
         .build =
             [](test::HostileFolderBuilder& folder, test::HostileFolderBuilder& /*outside*/) {
                 folder.file("addon.json");
                 return folder.fileOfRawName("local", "a\n-:0:0 note check.accepted.png");
             },
         .parts = {},
         .findings = {onFile(AddonCode::PackUnnamedFile,
                             "local/a%0A-:0:0%20note%20check.accepted.png")}},
        {.name = "folder/name-not-utf8",
         .build =
             [](test::HostileFolderBuilder& folder, test::HostileFolderBuilder& /*outside*/) {
                 folder.file("addon.json");
                 return folder.fileOfRawName("local", "a\xFF.png");
             },
         .parts = {},
         .findings = {onFile(AddonCode::PackUnnamedFile, "local/a%FF.png")}},
        {.name = "folder/5000-files",
         .build =
             [](test::HostileFolderBuilder& folder, test::HostileFolderBuilder& /*outside*/) {
                 folder.emptyFiles(5'000);
                 return true;
             },
         .parts = {},
         .findings = {Finding{
             .path = "walk", .code = AddonCode::PackTooManyFiles, .values = {integer(4'097)}}}},
        {.name = "folder/no-manifest",
         .build =
             [](test::HostileFolderBuilder& folder, test::HostileFolderBuilder& /*outside*/) {
                 folder.folder("shared");
                 return true;
             },
         .parts = {},
         .findings = {Finding{.path = "walk", .code = AddonCode::PackNoManifest}}},
    };
}

std::vector<Finding> findingsOf(const test::HostileFolderBuilder& folder,
                                const std::vector<std::string>& parts) {
    const ProjectFolderListing listing = ProjectFolderIterator::list(folder.path(), "walk");
    std::vector<Finding> findings = listing.findings;
    const PartSourceRuleChain sources(listing, "walk");
    for (const std::string& part : parts) {
        const PartSource source =
            sources.sourceOf({.name = part, .entry = "walkers", .place = kNamedAt});
        if (source.finding) {
            findings.push_back(*source.finding);
        }
    }
    for (const std::vector<Finding>& unused :
         {sources.unnamedFiles(parts), sources.leftOutFiles(parts)}) {
        findings.insert(findings.end(), unused.begin(), unused.end());
    }
    return findings;
}

} // namespace

TEST_CASE("each hostile folder gives its whole list of findings, twice alike",
          "[addons][packing][corpus]") {
    const std::vector<FolderVector> vectors = folderVectors();
    REQUIRE(vectors.size() == kFolderVectors);
    for (const FolderVector& vector : vectors) {
        SECTION(std::string(vector.name)) {
            test::HostileFolderBuilder outside("corpus-outside");
            test::HostileFolderBuilder folder("corpus-folder");
            if (!vector.build(folder, outside)) {
                SKIP("this system cannot hold the folder of " << vector.name);
            }
            CHECK(findingsOf(folder, vector.parts) == vector.findings);
            CHECK(findingsOf(folder, vector.parts) == vector.findings);
        }
    }
}
