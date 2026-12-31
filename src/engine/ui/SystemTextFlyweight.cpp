#include "engine/ui/SystemTextFlyweight.h"

#include <algorithm>
#include <set>

namespace gdl {
namespace {

constexpr char kFirstDrawable = ' ';
constexpr char kLastDrawable = '~';
constexpr char kStandIn = '?';

std::string drawableLine(std::string_view text) {
    std::string line(text);
    std::ranges::replace_if(
        line, [](char c) { return c < kFirstDrawable || c > kLastDrawable; }, kStandIn);
    return line;
}

Rect fittedArea(const Texture& picture, const Rect& box) {
    const auto width = static_cast<f32>(picture.width());
    const auto height = static_cast<f32>(picture.height());
    const f32 scale = std::min(box.width / width, box.height / height);
    return {.x = box.x, .y = box.y, .width = width * scale, .height = height * scale};
}

} // namespace

void SystemTextFlyweight::prepare(RenderDevice& device, std::span<const std::string> texts) {
    std::set<std::string> view;
    for (const std::string& text : texts) {
        const auto [line, isNew] = view.insert(drawableLine(text));
        if (isNew && !line->empty() && !m_pictures.contains(*line)) {
            m_pictures.emplace(*line, pictureOf(device, *line));
        }
    }
    const auto isOutsideTheView = [&view](const auto& entry) {
        return !view.contains(entry.first);
    };
    if (m_pictures.size() > kMostKept && std::ranges::any_of(m_pictures, isOutsideTheView)) {
        device.waitIdle();
        std::erase_if(m_pictures, isOutsideTheView);
    }
}

void SystemTextFlyweight::draw(Canvas& canvas, std::string_view text, const Rect& box,
                               Color color) const {
    const auto entry = m_pictures.find(drawableLine(text));
    if (entry != m_pictures.end()) {
        canvas.draw(*entry->second, fittedArea(*entry->second, box), color);
    }
}

void SystemTextFlyweight::release(RenderDevice& device) {
    if (!m_pictures.empty()) {
        device.waitIdle();
        m_pictures.clear();
    }
}

std::unique_ptr<Texture> SystemTextFlyweight::pictureOf(RenderDevice& device,
                                                        std::string_view line) const {
    const Image image = m_rasterizer(line, kPixelHeight);
    return device.createTexture({.width = image.width,
                                 .height = image.height,
                                 .filter = TextureFilter::Linear,
                                 .wrap = TextureWrap::ClampToEdge},
                                image.pixels);
}

} // namespace gdl
