#include "expansions/n64/menu/LegendsCaptionBlockBuilder.h"

#include <algorithm>
#include <utility>

#include "expansions/n64/hud/LegendsN64Frame.h"
#include "game/widgets/ScrollBox.h"

namespace gdl::game {

namespace {

constexpr s32 kFrameMiddle = static_cast<s32>(LegendsN64Frame::kWidth) / 2;
constexpr std::string_view kWordGaps = " \t\r";

} // namespace

LegendsCaptionBlockBuilder& LegendsCaptionBlockBuilder::text(std::string_view value) {
    m_text = value;
    return *this;
}

LegendsCaptionBlockBuilder& LegendsCaptionBlockBuilder::top(s32 value) {
    m_top = value;
    return *this;
}

LegendsCaptionBlockBuilder& LegendsCaptionBlockBuilder::scale(f32 value) {
    m_scale = value;
    return *this;
}

LegendsCaptionBlockBuilder& LegendsCaptionBlockBuilder::container(f32 value) {
    m_container = value > 0 ? std::min(value, LegendsN64Frame::kWidth) : LegendsN64Frame::kWidth;
    return *this;
}

std::vector<std::string> LegendsCaptionBlockBuilder::fitted(const std::string& line) const {
    if (static_cast<f32>(m_painter.measure(line, m_scale)) <= m_container) {
        return {line};
    }
    std::vector<std::string> result;
    std::string current;
    const std::string_view source{line};
    usize at = 0;
    while (at < source.size()) {
        const usize start = source.find_first_not_of(kWordGaps, at);
        if (start == std::string_view::npos) {
            break;
        }
        const usize end = std::min(source.find_first_of(kWordGaps, start), source.size());
        const std::string word{source.substr(start, end - start)};
        std::string joined = current;
        if (!joined.empty()) {
            joined += ' ';
        }
        joined += word;
        if (!current.empty() &&
            static_cast<f32>(m_painter.measure(joined, m_scale)) > m_container) {
            result.push_back(std::move(current));
            current = word;
        } else {
            current = std::move(joined);
        }
        at = end;
    }
    if (!current.empty() || result.empty()) {
        result.push_back(std::move(current));
    }
    return result;
}

LegendsCaptionBlock LegendsCaptionBlockBuilder::build() const {
    LegendsCaptionBlock block;
    if (m_text.empty()) {
        return block;
    }
    const s32 pitch = m_painter.lineHeight(m_scale);
    s32 top = m_top;
    for (const std::string& authored : ScrollBox::splitLines(m_text)) {
        for (std::string& line : fitted(authored)) {
            block.widest = std::max(block.widest, m_painter.measure(line, m_scale));
            block.lines.push_back({std::move(line), top});
            top += pitch;
        }
    }
    block.left = std::max(0, kFrameMiddle - block.widest / 2);
    return block;
}

} // namespace gdl::game
