#pragma once

#include <optional>
#include <span>
#include <string_view>

#include <nlohmann/json.hpp>

#include "engine/core/Types.h"

namespace gdl::game::lf {

/** Stop on excess nesting or duplicate decoded keys before accepting a JSON tree. */
std::optional<nlohmann::json> document(std::span<const u8> bytes);
bool validId(std::string_view value);
bool displayText(std::string_view value, usize limit, bool required, bool multiline = false);

}
