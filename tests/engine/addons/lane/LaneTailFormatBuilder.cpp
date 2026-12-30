#include "engine/addons/lane/LaneTailFormatBuilder.h"

#include <algorithm>
#include <cstddef>
#include <format>

namespace gdl::test {

namespace {

constexpr std::ptrdiff_t kFewestSpaces = 2;
constexpr std::ptrdiff_t kMostSpaces = 5;

bool isSoundBody(std::string_view body) {
    const std::ptrdiff_t spaces = std::ranges::count(body, ' ');
    return body.starts_with("spawn ") && !body.ends_with(' ') && !body.contains("  ") &&
           spaces >= kFewestSpaces && spaces <= kMostSpaces &&
           std::ranges::all_of(
               body, [](char character) { return character >= '\x20' && character <= '\x7E'; });
}

} // namespace

std::string LaneTailFormatBuilder::build(std::string_view body, const LaneTail& tail) {
    return std::format("{} at {} {} {} {} by {} {} {}", body, tail.point[0], tail.point[1],
                       tail.point[2], tail.yaw, tail.addon, tail.source, tail.serial);
}

bool LaneTailFormatBuilder::spells(std::string_view line, const LaneTail& tail) {
    const std::string_view body = line.substr(0, std::min(tail.bodyLength, line.size()));
    return isSoundBody(body) && build(body, tail) == line;
}

} // namespace gdl::test
