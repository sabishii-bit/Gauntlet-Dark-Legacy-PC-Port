#pragma once

#include <optional>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl {

class NearestWordVisitor {
public:
    explicit NearestWordVisitor(std::string_view word) noexcept;

    void visit(std::string_view candidate);
    std::optional<std::string_view> nearest() const noexcept;

private:
    std::string_view m_word;
    std::string_view m_nearest;
    usize m_distance;
    usize m_visited = 0;
};

} // namespace gdl
