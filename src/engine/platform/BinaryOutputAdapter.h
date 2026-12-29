#pragma once

#include <cstdio>

#include "engine/core/SpecialMembers.h"

namespace gdl {

class BinaryOutputAdapter {
public:
    explicit BinaryOutputAdapter(std::FILE* stream);
    ~BinaryOutputAdapter();
    GDL_NON_COPYABLE_NON_MOVABLE(BinaryOutputAdapter);

private:
    std::FILE* m_stream;
    int m_previousMode = -1;
};

} // namespace gdl
