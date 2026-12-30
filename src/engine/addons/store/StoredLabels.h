#pragma once

#include <string>
#include <variant>
#include <vector>

#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

namespace gdl {

struct StoredPresetField {
    std::string name;
    std::variant<bool, std::string> value;

    bool operator==(const StoredPresetField&) const = default;
};

struct StoredLabels {
    VersionNumbers version{};
    u16 api = 0;
    u16 draft = 0;
    VersionNumbers lowestGame{};
    PackageClass packageClass = PackageClass::Local;
    std::vector<std::string> kinds;
    std::string title;
    std::string author;
    std::string summary;
    std::string license;
    SaveEffect saveEffect = SaveEffect::None;
    std::vector<StoredPresetField> preset;

    bool operator==(const StoredLabels&) const = default;
};

} // namespace gdl
