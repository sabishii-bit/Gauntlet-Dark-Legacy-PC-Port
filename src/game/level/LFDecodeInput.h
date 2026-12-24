#pragma once

#include <cstdint>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::game {

bool isolateLFDecoder(int argc, char** argv);
std::vector<u8> readLFInput(std::uintptr_t handle);

}
