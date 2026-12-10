#pragma once

#include <span>
#include <string_view>
#include <vector>

#include "engine/assets/BitmapFont.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl::game {

/** A font the plates are lettered in: its cells, and its sheet's alpha as each texel's coverage
 * (the sheets' colour is white, or white weighted by that coverage, and is not used). */
struct PlateFont {
    const BitmapFont* glyphs = nullptr;
    u32 sheetWidth = 0;
    u32 sheetHeight = 0;
    std::vector<u8> coverage; ///< one byte a texel, rows top to bottom

    /** The alpha of an RGBA8 sheet `width` by `height`, kept for `glyphs`. */
    static PlateFont of(const BitmapFont& glyphs, u32 width, u32 height, std::span<const u8> rgba);
    bool has(char letter) const;
    /** How far `letter` moves the pen across at `across`: its cell's advance, or the space's. */
    f32 advance(char letter, f32 across) const;
    f32 width(std::string_view text, f32 across) const;
};

/** A band of the pad about a plate's letters: its colour, out to `reach` plate units. */
struct PlateRing {
    f32 reach = 0;
    Color color;
};

/** How a plate's letters are inked: their colour and the pad's bands about them, nearest
 * first. */
struct PlateInk {
    Color ink;
    std::span<const PlateRing> rings;
};

/**
 * The lettering of one of the Dreamcast shop's 128 by 32 item plates, painted into a single
 * picture the way the shop set's SHP_* plates are painted: dark letters on an opaque pad of
 * amber a unit or two about them, nothing darker than the ink outside them, and clear
 * elsewhere. Letters are placed in plate units and sampled from their own cell alone, the area
 * of each texel averaged, so a squeezed or shrunk letter keeps its shape and no neighbouring
 * cell bleeds in.
 */
class PlateLettering {
public:
    static constexpr s32 kWidth = 128;
    static constexpr s32 kHeight = 32;
    /** Texels a plate unit across and down. */
    static constexpr s32 kDetail = 2;
    /** Samples a texel takes across and down. */
    static constexpr s32 kSamples = 4;

    PlateLettering();

    /** Letters `letter` of `font` with its cell's top left at (`left`, `top`), the cell scaled
     * `across` and `down`; the pen's move. Nothing is drawn for a letter the font lacks. */
    f32 letter(const PlateFont& font, char letter, f32 left, f32 top, f32 across, f32 down);
    /** Letters `text` from (`left`, `top`); where the pen ends. */
    f32 text(const PlateFont& font, std::string_view text, f32 left, f32 top, f32 across, f32 down);
    /** Pads `box` as though it lay `reach` plate units off the ink: the way out's filled pad. */
    void pad(const Rect& box, f32 reach);

    /** How much of texel (`x`, `y`) the letters cover, 0 to 1. */
    f32 coverage(s32 x, s32 y) const;
    /** The plate as RGBA8, kWidth * kDetail by kHeight * kDetail texels, rows top to bottom:
     * `ink` where the letters cover it, each ring's colour within its reach of them, opaque out
     * to the last ring and clear past it. */
    std::vector<u8> paint(const PlateInk& ink) const;

private:
    static constexpr s32 kTexelsAcross = kWidth * kDetail;
    static constexpr s32 kTexelsDown = kHeight * kDetail;
    /** Where texel (`x`, `y`) is kept. */
    static usize texel(s32 x, s32 y);
    std::vector<f32> m_coverage;
    std::vector<f32> m_padReach; ///< a padded box's reach at each texel; far where none
};

} // namespace gdl::game
