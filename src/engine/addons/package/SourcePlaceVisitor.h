#pragma once

#include <vector>

#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

class SourcePlaceVisitor {
public:
    static constexpr usize kStride = 4'096;

    explicit SourcePlaceVisitor(const CheckedBytesProxy& text);

    void visit(PackageRefusal& refusal) const;
    void visit(SourcePosition& position, u64 place) const;

private:
    struct LineStart {
        u64 line = 1;
        u64 place = 0;
    };

    LineStart lineAfter(LineStart line, usize from, usize to) const;

    CheckedBytesProxy m_text;
    std::vector<LineStart> m_strides;
};

} // namespace gdl
