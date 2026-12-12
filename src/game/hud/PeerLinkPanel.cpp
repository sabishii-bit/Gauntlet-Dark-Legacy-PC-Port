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

f32 PeerLinkPanel::boxWidth(std::span<const Measure> rows) {
    const f32 mark = LinkIndicator::size(kMarkScale).x;
    f32 inner = 0;
    for (const auto& row : rows) {
        inner = std::max({inner, row.name, mark + kMarkGap + row.figure});
    }
    return inner + 2 * kPadding;
}

std::vector<PeerLinkPanel::Box> PeerLinkPanel::layout(std::span<const Measure> rows,
                                                      Extent2D extent) {
    std::vector<Box> boxes;
    const f32 width = windowWidth(extent);
    if (rows.empty() || width <= 0) {
        return boxes;
    }
    const f32 boxWidth = PeerLinkPanel::boxWidth(rows);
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

f32 PeerLinkPanel::widthOf(const Text& text) {
    if (text.texture == nullptr || text.texture->height() == 0) {
        return 0;
    }
    return kLineHeight * static_cast<f32>(text.texture->width()) /
           static_cast<f32>(text.texture->height());
}

void PeerLinkPanel::update(RenderDevice& device, std::span<const Row> rows) {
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
    return m_rows.empty() ? 0 : kMargin + boxWidth(measures());
}

void PeerLinkPanel::render(RenderDevice& device, Extent2D extent) const {
    const auto boxes = layout(measures(), extent);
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
