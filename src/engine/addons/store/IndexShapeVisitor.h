#pragma once

#include <array>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

namespace gdl {

enum class IndexDamage : u8 {
    None,
    Length,
    Json,
    Depth,
    Members,
    NoObject,
    Schema,
    MinGame,
    RepeatedKey,
    Packages
};

inline constexpr std::array<std::string_view, 10> kIndexDamageWords{
    "none",      "length", "json",     "depth",        "members",
    "no-object", "schema", "min-game", "repeated-key", "packages"};

struct IndexShape {
    IndexDamage damage = IndexDamage::None;
    bool repeatsAKey = false;
    std::vector<usize> brokenElements;

    bool operator==(const IndexShape&) const = default;
};

class IndexShapeVisitor {
public:
    static IndexShape visit(std::string_view text);
};

} // namespace gdl
