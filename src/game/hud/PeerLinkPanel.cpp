#include "game/hud/PeerLinkPanel.h"

#include <algorithm>
#include <exception>
#include <format>

#include "engine/core/Log.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/SystemFont.h"

#include "game/hud/LinkIndicator.h"

namespace gdl::game {
std::string PeerLinkPanel::figure(s32 pingMs) {
    return pingMs >= 0 ? std::format("{} ms", pingMs) : std::string("ping ?");
}

f32 PeerLinkPanel::windowWidth(Extent2D extent) {
    return extent.isZero()
               ? 0
               : kWindowRows * static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
}

f32 PeerLinkPanel::boxWidth(std::span<const Measure> rows, f32 figureRoom) {
    const f32 mark = LinkIndicator::size(kMarkScale).x;
    f32 inner = 0;
    for (const auto& row : rows) {
        inner = std::max({inner, row.name, mark + kMarkGap + std::max(row.figure, figureRoom)});
    }
    return inner + 2 * kPadding;
}

std::vector<PeerLinkPanel::Box> PeerLinkPanel::layout(std::span<const Measure> rows,
                                                      Extent2D extent, f32 figureRoom) {
    std::vector<Box> boxes;
    const f32 width = windowWidth(extent);
    if (rows.empty() || width <= 0) {
        return boxes;
    }
    const f32 boxWidth = PeerLinkPanel::boxWidth(rows, figureRoom);
    const f32 left = width - kMargin - boxWidth;
    const Vec2 mark = LinkIndicator::size(kMarkScale);
    for (usize index = 0; index < rows.size(); ++index) {
        const f32 top = kMargin + static_cast<f32>(index) * (kBoxHeight + kGap);
        const f32 x = left + kPadding;
        boxes.push_back(
            {{left, top, boxWidth, kBoxHeight},
             {x, top, rows[index].name, kLineHeight},
             {x, top + kMarkBottom - mark.y},
             {x + mark.x + kMarkGap, top + kFigureTop, rows[index].figure, kLineHeight}});
    }
    return boxes;
}

bool PeerLinkPanel::shows(f32 inset, Extent2D extent, Vec2 picture, bool scrollOver) {
    if (!scrollOver || inset <= 0 || extent.isZero() || picture.x <= 0 || picture.y <= 0) {
        return true;
    }
    const auto height = static_cast<f32>(extent.height);
    const Letterbox fit = fitFrame(picture.x, picture.y, static_cast<f32>(extent.width), height);
    const f32 pictureRight = (fit.offsetX + picture.x * fit.scale) * kWindowRows / height;
    return windowWidth(extent) - inset >= pictureRight;
}

void PeerLinkPanel::rasterize(RenderDevice& device, Text& text, std::string line) {
    if (text.line == line && (text.texture != nullptr || line.empty())) {
        return;
    }
    text.line = std::move(line);
    text.texture.reset();
    if (text.line.empty()) {
        return;
    }
    try {
        const auto image = rasterizeSystemText(text.line, kTextPixels);
        text.texture = device.createTexture(
            {image.width, image.height, TextureFilter::Linear, TextureWrap::ClampToEdge},
            image.pixels);
    } catch (const std::exception& error) {
        log::warn("Connection box text: {}", error.what());
    }
}

f32 PeerLinkPanel::drawnWidth(u32 width, u32 height) {
    return height == 0 ? 0 : kLineHeight * static_cast<f32>(width) / static_cast<f32>(height);
}

f32 PeerLinkPanel::widthOf(const Text& text) {
    return text.texture == nullptr ? 0 : drawnWidth(text.texture->width(), text.texture->height());
}

f32 PeerLinkPanel::widestFigure() {
    // The system fonts' digits are all one width, so the slowest figure is the widest of its
    // length.
    f32 widest = 0;
    for (const s32 pingMs : {kWidestPingMs, -1}) {
        try {
            const auto image = rasterizeSystemText(figure(pingMs), kTextPixels);
            widest = std::max(widest, drawnWidth(image.width, image.height));
        } catch (const std::exception& error) {
            log::warn("Connection box text: {}", error.what());
        }
    }
    return widest;
}

void PeerLinkPanel::update(RenderDevice& device, std::span<const Row> rows) {
    if (!m_figureRoom && !rows.empty()) {
        m_figureRoom = widestFigure();
    }
    m_rows.assign(rows.begin(), rows.end());
    m_names.resize(rows.size());
    m_figures.resize(rows.size());
    for (usize index = 0; index < rows.size(); ++index) {
        rasterize(device, m_names[index], rows[index].name);
        rasterize(device, m_figures[index], figure(rows[index].pingMs));
    }
}

void PeerLinkPanel::clear() {
    m_rows.clear();
    m_names.clear();
    m_figures.clear();
}

std::vector<PeerLinkPanel::Measure> PeerLinkPanel::measures() const {
    std::vector<Measure> result;
    result.reserve(m_rows.size());
    for (usize index = 0; index < m_rows.size(); ++index) {
        result.push_back({widthOf(m_names[index]), widthOf(m_figures[index])});
    }
    return result;
}

f32 PeerLinkPanel::inset() const {
    return m_rows.empty() ? 0 : kMargin + boxWidth(measures(), figureRoom());
}

void PeerLinkPanel::render(RenderDevice& device, Extent2D extent) const {
    const auto boxes = layout(measures(), extent, figureRoom());
    if (boxes.empty()) {
        return;
    }
    // Over everything, whatever depth the scene left.
    DrawState overlay;
    overlay.depthWrite = false;
    overlay.depthTest = false;
    Canvas canvas;
    canvas.begin(device, makeScreenProjection(windowWidth(extent), kWindowRows), overlay);
    for (usize index = 0; index < boxes.size(); ++index) {
        const auto& box = boxes[index];
        canvas.fill(box.area, kBackdrop);
        if (m_names[index].texture != nullptr) {
            canvas.draw(*m_names[index].texture, box.name, m_rows[index].color);
        }
        LinkIndicator::draw(canvas, box.mark, LinkIndicator::quality(m_rows[index].pingMs),
                            kMarkScale);
        if (m_figures[index].texture != nullptr) {
            canvas.draw(*m_figures[index].texture, box.figure);
        }
    }
    canvas.end();
}
} // namespace gdl::game
