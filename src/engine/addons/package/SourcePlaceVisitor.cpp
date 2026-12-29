#include "engine/addons/package/SourcePlaceVisitor.h"

#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

SourcePlaceVisitor::SourcePlaceVisitor(const CheckedBytesProxy& text) : m_text(text) {
    LineStart line;
    m_strides.push_back(line);
    for (usize from = 0; text.size() - from >= kStride; from += kStride) {
        line = lineAfter(line, from, from + kStride);
        m_strides.push_back(line);
    }
}

void SourcePlaceVisitor::visit(PackageRefusal& refusal) const {
    if (!refusal.place.has_value()) {
        return;
    }
    SourcePosition position = refusal.source.has_value() ? *refusal.source : SourcePosition{};
    visit(position, *refusal.place);
    refusal.source = position;
}

void SourcePlaceVisitor::visit(SourcePosition& position, u64 place) const {
    if (place > m_text.size()) {
        throw CheckedAccessError(AccessFault::Range);
    }
    const usize stride = static_cast<usize>(place) / kStride;
    const LineStart line =
        lineAfter(m_strides.at(stride), stride * kStride, static_cast<usize>(place));
    position.line = line.line;
    position.column = place - line.place + 1;
}

SourcePlaceVisitor::LineStart SourcePlaceVisitor::lineAfter(LineStart line, usize from,
                                                            usize to) const {
    for (usize at = from; at < to; ++at) {
        if (m_text.u8At(at) == '\n') {
            line = LineStart{.line = line.line + 1, .place = at + 1};
        }
    }
    return line;
}

} // namespace gdl
