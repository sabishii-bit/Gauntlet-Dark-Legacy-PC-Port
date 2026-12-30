#pragma once

#include <span>
#include <vector>

#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoreIndexMemento.h"

namespace gdl {

class SettingInheritanceBuilder {
public:
    static std::vector<StoredSetting> build(const PackageManifest& manifest,
                                            const StoreEntry& arriving,
                                            std::span<const StoreEntry> listed);
};

} // namespace gdl
