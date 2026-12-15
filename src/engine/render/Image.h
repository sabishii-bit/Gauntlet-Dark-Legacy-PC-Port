#pragma once

#include <span>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl {

/** How a picture's texels divide by alpha against an alpha test: those it drops, those drawn
 * partly see-through and those drawn whole. It tells a soft, blended picture from a cutout. */
struct TexelAlpha {
    static constexpr u32 kWholePercent = 100;

    usize clear = 0;   ///< below the test's floor: never drawn
    usize partial = 0; ///< drawn blended by their alpha
    usize opaque = 0;  ///< drawn whole, alpha 255

    /** The texels that are drawn at all. */
    usize visible() const { return partial + opaque; }
    /** Whether at least `percent` of the drawn texels are partly see-through; never when
     * nothing is drawn. */
    bool softAtLeast(u32 percent) const {
        return visible() > 0 && partial * kWholePercent >= visible() * percent;
    }
};

/** CPU-side RGBA8 image, rows stored top to bottom. */
struct Image {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> pixels;

    static Image filled(u32 width, u32 height, Color color);

    usize rowBytes() const { return usize{width} * 4; }
    std::span<u8> row(u32 y) { return std::span(pixels).subspan(y * rowBytes(), rowBytes()); }
    std::span<const u8> row(u32 y) const {
        return std::span(pixels).subspan(y * rowBytes(), rowBytes());
    }

    Color pixel(u32 x, u32 y) const;
    void setPixel(u32 x, u32 y, Color color);

    /** Counts every texel: clear below `clearBelow`, whole at 255, partly see-through
     * between. */
    TexelAlpha texelAlpha(u8 clearBelow) const;

    /** Gives every fully transparent texel the average colour of its nearest opaque
     * neighbours (alpha untouched), spreading outward until none is left beside one, so
     * that filtering across a cut-out edge blends into the texture's own colour rather than
     * whatever the file hid behind alpha zero. */
    void bleedIntoTransparent();
};

} // namespace gdl
