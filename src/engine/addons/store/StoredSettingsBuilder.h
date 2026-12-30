#pragma once

#include <span>
#include <vector>

#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Types.h"

namespace gdl {

class StoredSettingsBuilder {
public:
    static std::vector<s32> build(const PackageManifest& manifest,
                                  std::span<const StoredSetting> stored);
};

} // namespace gdl
