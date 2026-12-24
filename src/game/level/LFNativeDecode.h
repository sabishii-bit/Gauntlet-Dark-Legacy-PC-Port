#pragma once
#include <span>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::game {
using LFReadHandle = std::vector<u8> (*)(std::string_view);
bool validLFEnvironment(std::span<const u8> level);
int validateLFNative(std::span<char*> handles, usize role, usize index, LFReadHandle read);
}
