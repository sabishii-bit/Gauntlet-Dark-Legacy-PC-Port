#pragma once

#include <optional>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageRefusal.h"

namespace gdl {

class FindingPlaceAdapter {
public:
    static Finding inPackage(const EscapedText& packagePath, const PackageRefusal& refusal);
    static Finding inFolder(const EscapedText& folderPath, const PackageRefusal& refusal,
                            FindingPlace place);
    static Finding inSource(const EscapedText& folderPath, const PackageRefusal& refusal);
    static FindingPlace placeInSource(const std::optional<SourcePosition>& position);
};

} // namespace gdl
