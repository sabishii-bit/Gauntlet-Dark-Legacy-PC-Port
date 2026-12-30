#pragma once

#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

namespace gdl::game {

enum class WarmAnswer : u8 { Ready, NoName, LoadFailed };

class PaletteWarmStrategy {
public:
    virtual ~PaletteWarmStrategy() = default;

    virtual bool names(const PaletteEntry& entry, const PackageManifest& manifest) = 0;
    virtual WarmAnswer warm(const PaletteEntry& entry, const PackageManifest& manifest) = 0;
};

} // namespace gdl::game
