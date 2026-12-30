#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/store/PackagePartProxy.h"
#include "engine/core/Types.h"

namespace gdl {

class PackagePartImageAdapter final : public PackagePartReader {
public:
    PackagePartImageAdapter(std::shared_ptr<const std::vector<u8>> image,
                            std::shared_ptr<const AcceptedPackage> package) noexcept;

    std::optional<std::vector<u8>> readPart(usize part) override;

private:
    std::shared_ptr<const std::vector<u8>> m_image;
    std::shared_ptr<const AcceptedPackage> m_package;
};

} // namespace gdl
