#include "engine/addons/store/PackagePartImageAdapter.h"

#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/core/Types.h"

namespace gdl {

PackagePartImageAdapter::PackagePartImageAdapter(
    std::shared_ptr<const std::vector<u8>> image,
    std::shared_ptr<const AcceptedPackage> package) noexcept
    : m_image(std::move(image)), m_package(std::move(package)) {}

std::optional<std::vector<u8>> PackagePartImageAdapter::readPart(usize part) {
    const std::vector<PackagePart>& parts = m_package->parts.parts;
    if (part >= parts.size()) {
        return std::nullopt;
    }
    const PackagePart& wanted = parts.at(part);
    const std::span<const u8> image(*m_image);
    if (wanted.place > image.size() || wanted.bytes > image.size() - wanted.place) {
        return std::nullopt;
    }
    const std::span<const u8> bytes = image.subspan(wanted.place, wanted.bytes);
    return std::vector<u8>(bytes.begin(), bytes.end());
}

} // namespace gdl
