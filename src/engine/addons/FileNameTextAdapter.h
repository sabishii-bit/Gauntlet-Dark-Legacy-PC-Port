#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "engine/addons/EscapedText.h"

namespace gdl {

class FileNameTextAdapter {
public:
    static EscapedText fromPath(const std::filesystem::path& path);
    static EscapedText fromBytes(std::string_view bytes);
    static EscapedText fromUtf16(std::u16string_view units);
    static EscapedText fileInFolder(const EscapedText& folder, const EscapedText& file);

    static std::string utf8Of(const std::filesystem::path& path);
};

} // namespace gdl
