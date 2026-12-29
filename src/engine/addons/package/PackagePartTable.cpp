#include "engine/addons/package/PackagePartTable.h"

namespace gdl {

std::optional<usize> PackagePartTable::indexOfPart(std::string_view name) const {
    for (usize index = 0; index < parts.size(); ++index) {
        if (parts.at(index).name == name) {
            return index;
        }
    }
    return std::nullopt;
}

} // namespace gdl
