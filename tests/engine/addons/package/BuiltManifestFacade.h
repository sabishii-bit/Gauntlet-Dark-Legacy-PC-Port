#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl::test {

inline constexpr std::array<std::string_view, 2> kExpansionWords{"dc", "n64"};
inline constexpr VersionNumbers kGameUnderTest{1, 2, 0};

struct ManifestTables {
    u16 headerFormat = 1;
    VersionNumbers game = kGameUnderTest;
    std::span<const ApiLevelRow> levels = ManifestKeyFlyweight::levels();
    std::span<const ApiModuleRow> modules = ManifestKeyFlyweight::modules();
    std::span<const std::string_view> expansions = kExpansionWords;
};

struct ManifestReading {
    PackageManifest manifest;
    std::optional<PackageRefusal> refusal;
    std::vector<ManifestKey> unread;

    std::string characters(const std::optional<JsonText>& text) const;
};

class BuiltManifestFacade {
public:
    static ManifestReading read(std::string_view manifest, const ManifestTables& tables = {});
    static std::optional<PackageRefusal> refusalOf(std::span<const u8> package);
};

} // namespace gdl::test
