#pragma once

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/render/RenderTypes.h"

namespace gdl::game {
/** The online game's connection boxes: one per other player, stacked down the window's right
 * edge in the order given, each the character's name in the player's colour over the signal
 * mark and the round trip. They are laid out in a window space 384 rows tall, as the autosave
 * icon is, so they keep their size against the window's height and sit beside the picture on
 * a window wider than it. Rows come from whoever measures the links; this knows no session. */
class PeerLinkPanel {
public:
    struct Row {
        std::string name; ///< as written over the character's head
        Color color = Color::white();
        s32 pingMs = -1; ///< the round trip; negative while unknown
        bool operator==(const Row&) const = default;
    };
    /** How wide a row's name and figure are drawn, in window units. */
    struct Measure {
        f32 name = 0;
        f32 figure = 0;
    };
    /** Where a box and its parts go, in window units. */
    struct Box {
        Rect area;
        Rect name;
        Vec2 mark; ///< the signal mark's top-left corner
        Rect figure;
    };
    static constexpr f32 kWindowRows = 384;
    static constexpr f32 kMargin = 4;  ///< from the window's top and right edges
    static constexpr f32 kPadding = 2; ///< inside a box, left and right
    static constexpr f32 kGap = 2;     ///< between boxes
    /** A text line as drawn, its raster's padding and descent included. */
    static constexpr f32 kLineHeight = 9;
    /** Where the mark and figure line starts below a box's top. The name's line starts at the
     * top; their last and first rows hold only padding, so the lines overlap there. */
    static constexpr f32 kFigureTop = 7.5f;
    /** The mark stands on the figure's baseline, this far below a box's top. */
    static constexpr f32 kMarkBottom = 14.5f;
    static constexpr f32 kBoxHeight = 17;
    static constexpr f32 kMarkScale = 0.45f;
    static constexpr f32 kMarkGap = 2; ///< between the mark and the figure
    static constexpr u32 kTextPixels = 28;
    static constexpr Color kBackdrop = Color::rgba(0, 0, 0, 160);
    /** The slowest round trip whose figure the boxes keep room for, so that they stand still
     * as figures change; a link of a second or more widens them. */
    static constexpr s32 kWidestPingMs = 999;

    PeerLinkPanel() = default;
    ~PeerLinkPanel() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(PeerLinkPanel);

    /** The figure beside the mark: the round trip alone, or that it is unknown. */
    static std::string figure(s32 pingMs);
    /** The window space's width for `extent`; 0 for an empty extent. */
    static f32 windowWidth(Extent2D extent);
    /** One box per measured row, top to bottom, all as wide as the widest needs, a figure as
     * wide as `figureRoom` at the least, against the right edge of a window of `extent`. */
    static std::vector<Box> layout(std::span<const Measure> rows, Extent2D extent,
                                   f32 figureRoom = 0);
    /** Whether a stack reaching `inset` in from the right edge of a window of `extent` is
     * drawn: always while nothing covers the picture, a frame `picture` units big letterboxed
     * into the window; while a scroll lies open over the picture, only where the margin beside
     * it holds the stack, so that the boxes never cover the scroll. */
    static bool shows(f32 inset, Extent2D extent, Vec2 picture, bool scrollOver);

    /** Keeps `rows` for drawing, rasterizing only the names and figures that changed. */
    void update(RenderDevice& device, std::span<const Row> rows);
    void clear();
    const std::vector<Row>& rows() const { return m_rows; }
    /** How wide the widest figure a box keeps room for is drawn, `kWidestPingMs`'s or the
     * unknown one's, in window units; measured with the first rows, 0 before. */
    f32 figureRoom() const { return m_figureRoom.value_or(0); }
    /** How far the stack reaches in from the window's right edge, its margin included, in
     * window units; 0 while there is nothing to draw. */
    f32 inset() const;
    void render(RenderDevice& device, Extent2D extent) const;

private:
    struct Text {
        std::string line;
        std::unique_ptr<Texture> texture;
    };
    static void rasterize(RenderDevice& device, Text& text, std::string line);
    /** How wide a line rasterized `width` by `height` pixels is drawn, in window units. */
    static f32 drawnWidth(u32 width, u32 height);
    static f32 widthOf(const Text& text);
    /** The widest of the figures a box keeps room for, as drawn; 0 without a system font. */
    static f32 widestFigure();
    /** Every box's width: the widest row's name, or mark and figure (as wide as `figureRoom`
     * at the least), and the padding. */
    static f32 boxWidth(std::span<const Measure> rows, f32 figureRoom);
    std::vector<Measure> measures() const;

    std::vector<Row> m_rows;
    std::vector<Text> m_names;
    std::vector<Text> m_figures;
    std::optional<f32> m_figureRoom; ///< measured once, with the first rows
};
} // namespace gdl::game
