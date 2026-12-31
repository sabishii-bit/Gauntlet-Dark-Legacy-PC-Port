#pragma once

#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/Image.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/SystemFont.h"

namespace gdl {

class SystemTextFlyweight {
public:
    using Rasterizer = std::function<Image(std::string_view text, u32 pixelHeight)>;
    static constexpr u32 kPixelHeight = 32;
    static constexpr usize kMostKept = 64;

    explicit SystemTextFlyweight(Rasterizer rasterizer = rasterizeSystemText)
        : m_rasterizer(std::move(rasterizer)) {}

    void prepare(RenderDevice& device, std::span<const std::string> texts);
    void draw(Canvas& canvas, std::string_view text, const Rect& box, Color color) const;
    void release(RenderDevice& device);
    usize kept() const noexcept { return m_pictures.size(); }

private:
    std::unique_ptr<Texture> pictureOf(RenderDevice& device, std::string_view line) const;

    Rasterizer m_rasterizer;
    std::map<std::string, std::unique_ptr<Texture>> m_pictures;
};

} // namespace gdl
