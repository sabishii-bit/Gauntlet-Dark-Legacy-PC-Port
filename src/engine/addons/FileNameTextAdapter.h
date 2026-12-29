#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace gdl {

class FileNameTextAdapter {
public:
    static std::string fromPath(const std::filesystem::path& path);
    static std::string fromBytes(std::string_view bytes);
    static std::string fromUtf16(std::u16string_view units);

    static std::string utf8Of(const std::filesystem::path& path);
};

} // namespace gdl
