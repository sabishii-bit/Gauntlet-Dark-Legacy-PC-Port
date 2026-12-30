#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/PartSourceRuleChain.h"
#include "engine/addons/packing/ProjectFolderIterator.h"

using namespace gdl;

namespace {

EscapedText escaped(std::string_view name) {
    return FileNameTextAdapter::fromBytes(name);
}

RefusalValue word(AddonWord value) {
    return RefusalValue{.form = RefusalValueForm::Word, .word = value};
}

RefusalValue text(std::string_view value) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = std::string(value)};
}

ProjectFolderListing holding(std::initializer_list<std::string_view> names) {
    ProjectFolderListing listing;
    listing.complete = true;
    for (const std::string_view name : names) {
        listing.files.push_back({.name = std::string(name), .path = name});
    }
    std::ranges::sort(listing.files, {}, &ProjectFile::name);
    return listing;
}

NamedPart named(std::string_view name) {
    return NamedPart{
        .name = std::string(name), .entry = "walkers", .place = {.line = 14, .column = 44}};
}

Finding unportable(std::string_view name, AddonWord reason) {
    return Finding{.path = escaped("walk/addon.json"),
                   .place = {.line = 14, .column = 44},
                   .code = AddonCode::PackUnportableName,
                   .values = {text(name), word(reason)}};
}

Finding missing(std::string_view name) {
    return Finding{.path = escaped("walk/addon.json"),
                   .place = {.line = 14, .column = 44},
                   .code = AddonCode::ManifestPartMissing,
                   .values = {text("walkers"), text(name)}};
}

Finding onFile(AddonCode code, std::string_view name) {
    return Finding{
        .path = escaped("walk/" + std::string(name)), .code = code, .values = {text(name)}};
}

std::vector<std::string> paths(const std::vector<Finding>& findings) {
    std::vector<std::string> result;
    result.reserve(findings.size());
    for (const Finding& finding : findings) {
        result.push_back(finding.path.text());
    }
    return result;
}

} // namespace

TEST_CASE("a part's file is the one with exactly its name", "[addons][packing][parts]") {
    const ProjectFolderListing listing =
        holding({"addon.json", "shared/Stages.json", "shared/stages.json", "shared/stages.jsonx"});
    const PartSource source =
        PartSourceRuleChain(listing, escaped("walk")).sourceOf(named("shared/stages.json"));
    REQUIRE(source.file != nullptr);
    CHECK(source.file->name == "shared/stages.json");
    CHECK_FALSE(source.finding.has_value());
}

TEST_CASE("a part whose file differs in letter case names the file as it stands in the folder",
          "[addons][packing][parts]") {
    const ProjectFolderListing listing = holding({"Shared/a.json", "shared/STAGES.JSON"});
    const PartSourceRuleChain sources(listing, escaped("walk/"));
    const PartSource file = sources.sourceOf(named("shared/stages.json"));
    CHECK(file.file == nullptr);
    CHECK(file.finding == onFile(AddonCode::PackNameCase, "shared/STAGES.JSON"));
    CHECK(sources.sourceOf(named("shared/a.json")).finding ==
          onFile(AddonCode::PackNameCase, "Shared/a.json"));
}

TEST_CASE("only the 26 letters differ in case", "[addons][packing][parts]") {
    const ProjectFolderListing listing = holding({"shared/a@.json", "shared/a[.json"});
    const PartSourceRuleChain sources(listing, escaped("walk"));
    CHECK(sources.sourceOf(named("shared/a`.json")).finding == missing("shared/a`.json"));
    CHECK(sources.sourceOf(named("shared/a{.json")).finding == missing("shared/a{.json"));
    const ProjectFolderListing edges = holding({"shared/AZ.json"});
    CHECK(PartSourceRuleChain(edges, escaped("walk")).sourceOf(named("shared/az.json")).finding ==
          onFile(AddonCode::PackNameCase, "shared/AZ.json"));
}

TEST_CASE("a part without a file is missing at the place that names it",
          "[addons][packing][parts]") {
    const ProjectFolderListing listing = holding({"addon.json", "shared/stages.json"});
    const PartSourceRuleChain sources(listing, escaped("walk"));
    CHECK(sources.sourceOf(named("shared/stage.json")).file == nullptr);
    CHECK(sources.sourceOf(named("shared/stage.json")).finding == missing("shared/stage.json"));
    CHECK(sources.sourceOf(named("shared/a-name-of-more-than-32-characters.json")).finding ==
          missing("shared/a-name-of-more-than-32-characters.json"));
}

TEST_CASE("a part name with a segment that Windows gives to a device is refused",
          "[addons][packing][parts]") {
    const ProjectFolderListing listing = holding({"shared/con.json"});
    const PartSourceRuleChain sources(listing, escaped("walk"));
    for (const std::string_view device :
         {"con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4", "com5", "com6", "com7",
          "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"}) {
        for (const std::string& name : {"shared/" + std::string(device) + ".json",
                                        "shared/" + std::string(device) + "/a.json",
                                        "local/" + std::string(device) + ".v2/a.json",
                                        "local/" + std::string(device) + ".v2.json"}) {
            CAPTURE(name);
            const PartSource source = sources.sourceOf(named(name));
            CHECK(source.file == nullptr);
            CHECK(source.finding == unportable(name, AddonWord::Device));
        }
    }
}

TEST_CASE("a name that only resembles a device's is looked up like any other",
          "[addons][packing][parts]") {
    const std::initializer_list<std::string_view> names{"shared/com0.json",  "shared/com10.json",
                                                        "shared/a.con.json", "shared/cons.json",
                                                        "shared/con-a.json", "shared/lpt.json"};
    const ProjectFolderListing listing = holding(names);
    const PartSourceRuleChain sources(listing, escaped("walk"));
    for (const std::string_view name : names) {
        CAPTURE(name);
        CHECK(sources.sourceOf(named(name)).file != nullptr);
    }
}

TEST_CASE("a part name with a segment that ends in a dot is refused, after the devices",
          "[addons][packing][parts]") {
    const ProjectFolderListing listing = holding({"shared/a./b.json"});
    const PartSourceRuleChain sources(listing, escaped("walk"));
    CHECK(sources.sourceOf(named("shared/a./b.json")).file == nullptr);
    CHECK(sources.sourceOf(named("shared/a./b.json")).finding ==
          unportable("shared/a./b.json", AddonWord::Dot));
    CHECK(sources.sourceOf(named("shared/a./nul.json")).finding ==
          unportable("shared/a./nul.json", AddonWord::Device));
}

TEST_CASE("a part behind a link has no file and no second finding", "[addons][packing][parts]") {
    ProjectFolderListing listing = holding({"addon.json"});
    listing.links = {"local", "shared/a.json"};
    const PartSourceRuleChain sources(listing, escaped("walk"));
    for (const std::string_view name : {"local/b.json", "local/deep/b.json", "shared/a.json"}) {
        CAPTURE(name);
        CHECK(sources.sourceOf(named(name)).file == nullptr);
        CHECK_FALSE(sources.sourceOf(named(name)).finding.has_value());
    }
    CHECK(sources.sourceOf(named("shared/a.jsonx")).finding == missing("shared/a.jsonx"));
    CHECK(sources.sourceOf(named("shared/b.json")).finding == missing("shared/b.json"));
}

TEST_CASE("a file for a part that no entry names is an error, and any other file is left out",
          "[addons][packing][parts]") {
    const ProjectFolderListing listing = holding(
        {"README.md", "addon.json", "art.png", "local/a.json", "local/b.luau", "local/c.pcm",
         "local/d.png", "local/e.qoa", "local/f.qoi", "local/g.wav", "local/h.JSON", "local/i.txt",
         "localised/j.json", "shared/addon.json", "shared/k.json"});
    const PartSourceRuleChain sources(listing, escaped("walk"));
    const std::vector<std::string> parts{"shared/k.json"};
    CHECK(paths(sources.unnamedFiles(parts)) ==
          std::vector<std::string>{"walk/local/a.json", "walk/local/b.luau", "walk/local/c.pcm",
                                   "walk/local/d.png", "walk/local/e.qoa", "walk/local/f.qoi",
                                   "walk/local/g.wav", "walk/shared/addon.json"});
    CHECK(sources.unnamedFiles(parts).at(0) == onFile(AddonCode::PackUnnamedFile, "local/a.json"));
    CHECK(paths(sources.leftOutFiles(parts)) ==
          std::vector<std::string>{"walk/README.md", "walk/art.png", "walk/local/h.JSON",
                                   "walk/local/i.txt", "walk/localised/j.json"});
    CHECK(sources.leftOutFiles(parts).at(0) == onFile(AddonCode::PackLeftOut, "README.md"));
}

TEST_CASE("a file that its part names in another letter case is no unnamed file",
          "[addons][packing][parts]") {
    const std::vector<std::string> parts{"shared/stages.json"};
    const ProjectFolderListing onlyAnotherCase = holding({"addon.json", "shared/Stages.json"});
    CHECK(PartSourceRuleChain(onlyAnotherCase, escaped("walk")).unnamedFiles(parts).empty());
    const ProjectFolderListing both =
        holding({"addon.json", "shared/Stages.json", "shared/stages.json"});
    CHECK(PartSourceRuleChain(both, escaped("walk")).unnamedFiles(parts) ==
          std::vector<Finding>{onFile(AddonCode::PackUnnamedFile, "shared/Stages.json")});
}

TEST_CASE("a name that a refused entry gives counts as named whatever it looks like",
          "[addons][packing][parts]") {
    const ProjectFolderListing listing =
        holding({"addon.json", "notes.txt", "shared/a b.json", "shared/con.json"});
    const PartSourceRuleChain sources(listing, escaped("walk"));
    const std::vector<std::string> parts{"notes.txt", "shared/a b.json", "shared/con.json"};
    CHECK(sources.unnamedFiles(parts).empty());
    CHECK(sources.leftOutFiles(parts).empty());
}

TEST_CASE("a listing that is given up cannot be searched for parts", "[addons][packing][parts]") {
    STATIC_CHECK_FALSE(
        std::is_constructible_v<PartSourceRuleChain, ProjectFolderListing, EscapedText>);
    STATIC_CHECK(
        std::is_constructible_v<PartSourceRuleChain, const ProjectFolderListing&, EscapedText>);
}
