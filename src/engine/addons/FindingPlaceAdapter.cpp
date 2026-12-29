#include "engine/addons/FindingPlaceAdapter.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

constexpr std::string_view kJsonSuffix = ".json";
constexpr std::string_view kFolderEnds = "/\\";
constexpr u64 kFirstLine = 1;
constexpr u64 kFirstColumn = 1;

FindingPlace placeInPackage(const PackageRefusal& refusal) {
    if (!refusal.place) {
        return {};
    }
    if (refusal.part.ends_with(kJsonSuffix)) {
        return {.line = kFirstLine, .column = *refusal.place + kFirstColumn};
    }
    return {.line = 0, .column = *refusal.place};
}

std::array<RefusalValue, kMostAddonCodeValues> valuesOf(const PackageRefusal& refusal) {
    static_assert(kMostRefusalValues <= kMostAddonCodeValues);
    std::array<RefusalValue, kMostAddonCodeValues> values{};
    std::ranges::copy(refusal.values, values.begin());
    return values;
}

} // namespace

Finding FindingPlaceAdapter::inPackage(std::string_view packagePath,
                                       const PackageRefusal& refusal) {
    return Finding{.path = std::string(packagePath),
                   .part = refusal.part,
                   .place = placeInPackage(refusal),
                   .code = refusal.code,
                   .values = valuesOf(refusal)};
}

Finding FindingPlaceAdapter::inFolder(std::string_view folderPath, const PackageRefusal& refusal,
                                      FindingPlace place) {
    return Finding{.path = refusal.part.empty() ? std::string(folderPath)
                                                : fileInFolder(folderPath, refusal.part),
                   .place = place,
                   .code = refusal.code,
                   .values = valuesOf(refusal)};
}

Finding FindingPlaceAdapter::inSource(std::string_view folderPath, const PackageRefusal& refusal) {
    return inFolder(folderPath, refusal, placeInSource(refusal.source));
}

FindingPlace FindingPlaceAdapter::placeInSource(const std::optional<SourcePosition>& position) {
    return position ? FindingPlace{.line = position->line, .column = position->column}
                    : FindingPlace{};
}

std::string FindingPlaceAdapter::fileInFolder(std::string_view folderPath,
                                              std::string_view filePath) {
    std::string path(folderPath.substr(0, folderPath.find_last_not_of(kFolderEnds) + 1));
    path += '/';
    path += filePath;
    return path;
}

} // namespace gdl
