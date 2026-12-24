#pragma once

#include <filesystem>
#include <string>

#include "engine/core/Types.h"

namespace gdl::game {
struct CharacterSave;

namespace lf {
CharacterSave loadSlot(const std::filesystem::path& file, const std::string& key);
void storeSlot(const std::filesystem::path& file, const CharacterSave& save);
bool mergeRoster(const std::filesystem::path& directory, const std::string& key, u16 reward,
                 u16& visible);
}
}
