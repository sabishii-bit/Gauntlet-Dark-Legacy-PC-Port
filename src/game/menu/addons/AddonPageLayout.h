#pragma once

#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl::game {

struct AddonPageRowAreas {
    Rect id;
    Rect state;
    Rect kinds;
    Rect saves;
    Rect code;
};

struct AddonPageLayout {
    static constexpr f32 kCanvasWidth = 512.0f;
    static constexpr f32 kCanvasHeight = 384.0f;

    static constexpr Rect kPanelArea{28.0f, 30.0f, 456.0f, 324.0f};
    static constexpr Rect kTitleArea{44.0f, 42.0f, 424.0f, 23.0f};
    static constexpr Rect kFirstRunLineArea{44.0f, 76.0f, 424.0f, 14.0f};
    static constexpr Rect kButtonArea{44.0f, 302.0f, 424.0f, 24.0f};
    static constexpr Rect kFootArea{44.0f, 331.0f, 424.0f, 15.0f};
    static constexpr f32 kRunLineStep = 16.0f;

    static constexpr f32 kRowsTop = 98.0f;
    static constexpr f32 kRowsBottom = 296.0f;
    static constexpr f32 kRowStep = 33.0f;
    static constexpr usize kRunLinesAboveRows = 1;
    static constexpr AddonPageRowAreas kAreasOfARow{.id = {50.0f, 0.0f, 290.0f, 15.0f},
                                                    .state = {346.0f, 0.0f, 122.0f, 15.0f},
                                                    .kinds = {50.0f, 16.0f, 190.0f, 12.0f},
                                                    .saves = {246.0f, 16.0f, 94.0f, 12.0f},
                                                    .code = {346.0f, 16.0f, 122.0f, 12.0f}};

    static constexpr f32 kBarX = 476.0f;
    static constexpr f32 kBarWidth = 3.0f;
    static constexpr f32 kBarMarkSize = 4.0f;
    static constexpr f32 kBarMarkGap = 3.0f;
    static constexpr f32 kBarReach = kBarMarkSize + 1.0f;
    static constexpr f32 kShortestThumb = kBarMarkSize * 2.0f;

    static constexpr Rect kBarTrackArea{
        kBarX - kBarWidth / 2.0f, kRowsTop + kBarMarkSize + kBarMarkGap, kBarWidth,
        kRowsBottom - kRowsTop - 2.0f * (kBarMarkSize + kBarMarkGap)};
    static constexpr Rect kBarClickArea{kBarX - kBarReach, kRowsTop - kBarMarkGap, kBarReach * 2.0f,
                                        kRowsBottom - kRowsTop + 2.0f * kBarMarkGap};
};

struct AddonPageRowsPlace {
    f32 top = AddonPageLayout::kRowsTop;
    usize inView = 0;
};

struct AddonPageBar {
    Rect track;
    Rect thumb;
    Rect click;
};

constexpr Rect movedDown(Rect area, f32 distance) {
    area.y += distance;
    return area;
}

constexpr Rect runLineArea(usize line) {
    return movedDown(AddonPageLayout::kFirstRunLineArea,
                     AddonPageLayout::kRunLineStep * static_cast<f32>(line));
}

constexpr AddonPageRowsPlace rowsBelow(usize lines) {
    const usize further = lines > AddonPageLayout::kRunLinesAboveRows
                              ? lines - AddonPageLayout::kRunLinesAboveRows
                              : 0;
    const f32 top =
        AddonPageLayout::kRowsTop + AddonPageLayout::kRunLineStep * static_cast<f32>(further);
    const f32 room = AddonPageLayout::kRowsBottom - top;
    return {.top = top,
            .inView = room > 0.0f ? static_cast<usize>(room / AddonPageLayout::kRowStep) : 0};
}

constexpr AddonPageRowAreas rowAreas(const AddonPageRowsPlace& place, usize row) {
    const f32 top = place.top + AddonPageLayout::kRowStep * static_cast<f32>(row);
    const AddonPageRowAreas& areas = AddonPageLayout::kAreasOfARow;
    return {.id = movedDown(areas.id, top),
            .state = movedDown(areas.state, top),
            .kinds = movedDown(areas.kinds, top),
            .saves = movedDown(areas.saves, top),
            .code = movedDown(areas.code, top)};
}

} // namespace gdl::game
