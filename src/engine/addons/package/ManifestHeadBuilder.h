#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct PlacedVersion {
    usize place = 0;
    VersionNumbers numbers{};
};

std::optional<PlacedVersion> readVersion(JsonShapeDecorator& shape, std::string_view key);

class ManifestHeadBuilder {
public:
    ManifestHeadBuilder(const CheckedBytesProxy& text, u16 headerFormat,
                        std::span<const ApiLevelRow> levels) noexcept;

    void build(JsonShapeDecorator& shape, PackageManifest& manifest) const;

private:
    void take(ManifestKey key, JsonShapeDecorator& shape, PackageManifest& manifest) const;
    void takeFormat(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    void takeId(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    static void takeVersion(JsonShapeDecorator& shape, PackageManifest& manifest);
    void takeLevel(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    std::optional<ApiLevelRow> declaredLevel(JsonShapeDecorator& shape) const;

    CheckedBytesProxy m_text;
    u16 m_headerFormat;
    std::span<const ApiLevelRow> m_levels;
};

} // namespace gdl
