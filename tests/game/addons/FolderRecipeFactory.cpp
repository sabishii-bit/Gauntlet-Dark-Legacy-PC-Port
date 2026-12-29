#include "FolderRecipeFactory.h"

#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"

#include "SampleTextFlyweight.h"

namespace gdl::test {

namespace {

using Sample = SampleTextFlyweight;

void walk(HostileFolderBuilder& folder, std::string_view manifest = Sample::kWalk,
          std::string_view stages = Sample::kStages) {
    folder.file(Sample::kManifestName, manifest).file(Sample::kStagesName, stages);
}

std::string manifestWithTwoFaults() {
    return Sample::changed(Sample::changed(Sample::kWalk, "evening-walk", "Evening"),
                           "A few walkers after two minutes.", std::string(161, 'a'));
}

std::string manifestAboveTheLimit() {
    std::string manifest(Sample::kWalk);
    manifest.resize(PackageLimits::kMostManifestSourceBytes + 1, ' ');
    return manifest;
}

std::string stagesThatPlaceWalkers(usize times) {
    constexpr usize kFirstNumber = 100;
    std::string entries;
    for (usize number = kFirstNumber; number < kFirstNumber + times; ++number) {
        entries += entries.empty() ? "" : ",";
        entries +=
            R"({"id":"w)" + std::to_string(number) + R"(","what":"walkers","point":[10,0,-4.5]})";
    }
    return R"({"format":1,"levels":{"base:G1":[)" + entries + "]}}";
}

const std::map<std::string_view, std::function<void(HostileFolderBuilder&)>>& folders() {
    using Folder = HostileFolderBuilder;
    static const std::map<std::string_view, std::function<void(Folder&)>> kFolders{
        {"evening-walk-folder", [](Folder& folder) { walk(folder); }},
        {"evening-walk-folder-with-a-readme",
         [](Folder& folder) {
             walk(folder);
             folder.file("README.md", "A few walkers.");
         }},
        {"evening-walk-folder-with-the-id-evening-and-a-summary-of-161-characters",
         [](Folder& folder) { walk(folder, manifestWithTwoFaults()); }},
        {"evening-walk-folder-without-a-manifest",
         [](Folder& folder) { folder.file(Sample::kStagesName, Sample::kStages); }},
        {"evening-walk-folder-with-a-link-at-shared-more",
         [](Folder& folder) {
             walk(folder);
             if (!folder.linkedFolder("shared/more", folder.path().parent_path())) {
                 throw std::runtime_error("this system made no link to a folder");
             }
         }},
        {"evening-walk-folder-with-the-kind-stage-lits",
         [](Folder& folder) {
             walk(folder, Sample::changed(Sample::kWalk, "stage-list", "stage-lits"));
         }},
        {"evening-walk-folder-with-an-upper-case-file-name",
         [](Folder& folder) {
             folder.file(Sample::kManifestName, Sample::kWalk)
                 .file("shared/Stages.json", Sample::kStages);
         }},
        {"evening-walk-folder-whose-manifest-names-con-json",
         [](Folder& folder) {
             folder.file(Sample::kManifestName,
                         Sample::changed(Sample::kWalk, Sample::kStagesName, "shared/con.json"));
         }},
        {"evening-walk-folder-with-an-unnamed-definition",
         [](Folder& folder) {
             walk(folder);
             folder.file("shared/more.json", Sample::kStages);
         }},
        {"evening-walk-folder-with-a-manifest-of-131073-bytes",
         [](Folder& folder) { walk(folder, manifestAboveTheLimit()); }},
        {"evening-walk-folder-with-a-byte-order-mark",
         [](Folder& folder) { walk(folder, "\xEF\xBB\xBF" + std::string(Sample::kWalk)); }},
        {"folder-of-4097-entries",
         [](Folder& folder) { folder.emptyFiles(PackageLimits::kMostFolderEntries + 1); }},
        {"evening-walk-folder-that-places-walkers-130-times",
         [](Folder& folder) { walk(folder, Sample::kWalk, stagesThatPlaceWalkers(130)); }},
    };
    return kFolders;
}

} // namespace

void FolderRecipeFactory::create(std::string_view input, HostileFolderBuilder& folder) {
    const auto found = folders().find(input);
    if (found == folders().end()) {
        throw std::invalid_argument("no recipe for " + std::string(input));
    }
    found->second(folder);
}

} // namespace gdl::test
