#include "expansions/dreamcast/shop/LegendsDreamcastPlateInk.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gdl::game {

namespace {

/** Where a letter counts as ink for the pad about it. */
constexpr f32 kInkCoverage = 0.5f;
constexpr f32 kFar = std::numeric_limits<f32>::max();
/** A plate unit's texels, and a texel's samples, across. */
constexpr auto kTexelsPerUnit = static_cast<f32>(PlateLettering::kDetail);
constexpr auto kSamplesPerTexel = static_cast<f32>(PlateLettering::kSamples);

u8 mixed(u8 from, u8 to, f32 amount) {
    const f32 value = static_cast<f32>(from) + (static_cast<f32>(to) - static_cast<f32>(from)) *
                                                   std::clamp(amount, 0.0f, 1.0f);
    return static_cast<u8>(std::lround(std::clamp(value, 0.0f, 255.0f)));
}

} // namespace

PlateFont PlateFont::of(const BitmapFont& glyphs, u32 width, u32 height, std::span<const u8> rgba) {
    PlateFont font{.glyphs = &glyphs, .sheetWidth = width, .sheetHeight = height, .coverage = {}};
    const usize texels = usize{width} * height;
    if (rgba.size() < texels * 4) {
        font.sheetWidth = 0;
        font.sheetHeight = 0;
        return font;
    }
    font.coverage.resize(texels);
    for (usize i = 0; i < texels; ++i) {
        font.coverage[i] = rgba[i * 4 + 3];
    }
    return font;
}

bool PlateFont::has(char letter) const {
    const BitmapGlyph* glyph = glyphs == nullptr ? nullptr : glyphs->glyph(static_cast<u8>(letter));
    return glyph != nullptr && glyph->width > 0;
}

f32 PlateFont::advance(char letter, f32 across) const {
    if (glyphs == nullptr) {
        return 0;
    }
    if (const BitmapGlyph* glyph = glyphs->glyph(static_cast<u8>(letter));
        glyph != nullptr && glyph->width > 0) {
        return static_cast<f32>(glyph->width) * across;
    }
    return letter == ' ' ? static_cast<f32>(glyphs->spaceWidth()) * across : 0.0f;
}

f32 PlateFont::width(std::string_view text, f32 across) const {
    f32 width = 0;
    for (const char letter : text) {
        width += advance(letter, across);
    }
    return width;
}

PlateLettering::PlateLettering()
    : m_coverage(static_cast<usize>(kTexelsAcross * kTexelsDown), 0.0f),
      m_padReach(static_cast<usize>(kTexelsAcross * kTexelsDown), kFar) {}

f32 PlateLettering::letter(const PlateFont& font, char letter, f32 left, f32 top, f32 across,
                           f32 down) {
    const f32 advance = font.advance(letter, across);
    const BitmapGlyph* glyph =
        font.glyphs == nullptr ? nullptr : font.glyphs->glyph(static_cast<u8>(letter));
    if (glyph == nullptr || glyph->width <= 0 || !(across > 0) || !(down > 0)) {
        return advance;
    }
    const s32 columns = glyph->columns > 0 ? glyph->columns : glyph->width;
    const s32 rows = glyph->rows > 0 ? glyph->rows : font.glyphs->height();
    const f32 cellLeft = left + static_cast<f32>(glyph->lead) * across;
    const f32 cellTop = top + static_cast<f32>(glyph->top) * down;
    const s32 firstX = std::max(static_cast<s32>(std::floor(cellLeft * kTexelsPerUnit)), 0);
    const s32 lastX =
        std::min(static_cast<s32>(
                     std::ceil((cellLeft + static_cast<f32>(columns) * across) * kTexelsPerUnit)),
                 kTexelsAcross);
    const s32 firstY = std::max(static_cast<s32>(std::floor(cellTop * kTexelsPerUnit)), 0);
    const s32 lastY = std::min(
        static_cast<s32>(std::ceil((cellTop + static_cast<f32>(rows) * down) * kTexelsPerUnit)),
        kTexelsDown);
    const auto sheetWidth = static_cast<s32>(font.sheetWidth);
    const auto sheetHeight = static_cast<s32>(font.sheetHeight);
    for (s32 y = firstY; y < lastY; ++y) {
        for (s32 x = firstX; x < lastX; ++x) {
            u32 sum = 0;
            for (s32 j = 0; j < PlateLettering::kSamples; ++j) {
                for (s32 i = 0; i < PlateLettering::kSamples; ++i) {
                    const f32 plateX =
                        (static_cast<f32>(x) + (static_cast<f32>(i) + 0.5f) / kSamplesPerTexel) /
                        kTexelsPerUnit;
                    const f32 plateY =
                        (static_cast<f32>(y) + (static_cast<f32>(j) + 0.5f) / kSamplesPerTexel) /
                        kTexelsPerUnit;
                    const f32 cellX = (plateX - cellLeft) / across;
                    const f32 cellY = (plateY - cellTop) / down;
                    if (cellX < 0 || cellY < 0 || cellX >= static_cast<f32>(columns) ||
                        cellY >= static_cast<f32>(rows)) {
                        continue;
                    }
                    const s32 sheetX = glyph->x + static_cast<s32>(cellX);
                    const s32 sheetY = glyph->y + static_cast<s32>(cellY);
                    if (sheetX < sheetWidth && sheetY < sheetHeight) {
                        sum += font.coverage[(static_cast<usize>(sheetY) * font.sheetWidth) +
                                             static_cast<usize>(sheetX)];
                    }
                }
            }
            const f32 covered =
                static_cast<f32>(sum) / (kSamplesPerTexel * kSamplesPerTexel * 255.0f);
            f32& kept = m_coverage[texel(x, y)];
            kept = std::max(kept, covered);
        }
    }
    return advance;
}

f32 PlateLettering::text(const PlateFont& font, std::string_view text, f32 left, f32 top,
                         f32 across, f32 down) {
    f32 pen = left;
    for (const char each : text) {
        pen += letter(font, each, pen, top, across, down);
    }
    return pen;
}

void PlateLettering::pad(const Rect& box, f32 reach) {
    for (s32 y = 0; y < kTexelsDown; ++y) {
        for (s32 x = 0; x < kTexelsAcross; ++x) {
            const f32 plateX = (static_cast<f32>(x) + 0.5f) / kTexelsPerUnit;
            const f32 plateY = (static_cast<f32>(y) + 0.5f) / kTexelsPerUnit;
            if (plateX >= box.x && plateX < box.right() && plateY >= box.y &&
                plateY < box.y + box.height) {
                f32& kept = m_padReach[texel(x, y)];
                kept = std::min(kept, reach);
            }
        }
    }
}

usize PlateLettering::texel(s32 x, s32 y) {
    return (static_cast<usize>(y) * static_cast<usize>(kTexelsAcross)) + static_cast<usize>(x);
}

f32 PlateLettering::coverage(s32 x, s32 y) const {
    if (x < 0 || y < 0 || x >= kTexelsAcross || y >= kTexelsDown) {
        return 0;
    }
    return m_coverage[texel(x, y)];
}

std::vector<u8> PlateLettering::paint(const PlateInk& ink) const {
    std::vector<u8> texels(static_cast<usize>(kTexelsAcross * kTexelsDown) * 4, 0);
    const f32 reach = ink.rings.empty() ? 0.0f : ink.rings.back().reach;
    const s32 window = static_cast<s32>(std::ceil(reach * kTexelsPerUnit)) + 1;
    for (s32 y = 0; y < kTexelsDown; ++y) {
        for (s32 x = 0; x < kTexelsAcross; ++x) {
            // The nearest inked texel, in plate units.
            f32 nearest = m_padReach[texel(x, y)];
            for (s32 v = std::max(y - window, 0); v <= std::min(y + window, kTexelsDown - 1); ++v) {
                for (s32 u = std::max(x - window, 0); u <= std::min(x + window, kTexelsAcross - 1);
                     ++u) {
                    if (m_coverage[texel(u, v)] >= kInkCoverage) {
                        const auto across = static_cast<f32>(u - x);
                        const auto down = static_cast<f32>(v - y);
                        nearest = std::min(nearest, std::sqrt(across * across + down * down) /
                                                        kTexelsPerUnit);
                    }
                }
            }
            const PlateRing* ring = nullptr;
            f32 opaque = 0;
            for (const PlateRing& band : ink.rings) {
                if (nearest <= band.reach) {
                    ring = &band;
                    opaque = 1;
                    break;
                }
            }
            if (ring == nullptr && !ink.rings.empty() && nearest < reach + 1.0f / kTexelsPerUnit) {
                // The pad's outer edge, smoothed over a texel.
                ring = &ink.rings.back();
                opaque = 1.0f - (nearest - reach) * kTexelsPerUnit;
            }
            const f32 covered = m_coverage[texel(x, y)];
            const Color under = ring != nullptr ? ring->color : ink.ink;
            const auto at = texel(x, y) * 4;
            texels[at] = mixed(under.r, ink.ink.r, covered);
            texels[at + 1] = mixed(under.g, ink.ink.g, covered);
            texels[at + 2] = mixed(under.b, ink.ink.b, covered);
            texels[at + 3] = mixed(0, 255, std::max(opaque, covered));
        }
    }
    return texels;
}

} // namespace gdl::game
