#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"
#include "engine/ui/TextPainter.h"

#include "expansions/n64/hud/LegendsN64Frame.h"

namespace gdl::game {

struct LegendsCaptionLine {
    std::string text;
    s32 top = 0;
};

struct LegendsCaptionBlock {
    s32 left = 0;
    s32 widest = 0;
    std::vector<LegendsCaptionLine> lines;
};

class LegendsCaptionBlockBuilder {
public:
    explicit LegendsCaptionBlockBuilder(const TextPainter& painter) : m_painter(painter) {}

    LegendsCaptionBlockBuilder& text(std::string_view value);
    LegendsCaptionBlockBuilder& top(s32 value);
    LegendsCaptionBlockBuilder& scale(f32 value);
    LegendsCaptionBlockBuilder& container(f32 value);
    LegendsCaptionBlock build() const;

private:
    std::vector<std::string> fitted(const std::string& line) const;

    const TextPainter& m_painter;
    std::string m_text;
    s32 m_top = 0;
    f32 m_scale = 1;
    f32 m_container = LegendsN64Frame::kWidth;
};

} // namespace gdl::game
