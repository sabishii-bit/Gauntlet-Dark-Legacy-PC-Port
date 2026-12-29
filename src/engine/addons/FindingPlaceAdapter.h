#pragma once

#include <string>
#include <string_view>

#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageRefusal.h"

namespace gdl {

class FindingPlaceAdapter {
public:
    static Finding inPackage(std::string_view packagePath, const PackageRefusal& refusal);
    static Finding inFolder(std::string_view folderPath, const PackageRefusal& refusal,
                            FindingPlace place);

    static std::string fileInFolder(std::string_view folderPath, std::string_view filePath);
};

} // namespace gdl
