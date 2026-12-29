#pragma once

#include <filesystem>
#include <string_view>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl::test {

class HostileFolderBuilder {
public:
    explicit HostileFolderBuilder(std::string_view name);
    ~HostileFolderBuilder();
    GDL_NON_COPYABLE_NON_MOVABLE(HostileFolderBuilder);

    const std::filesystem::path& path() const noexcept;

    HostileFolderBuilder& file(std::string_view name, std::string_view text = "");
    HostileFolderBuilder& folder(std::string_view name);
    HostileFolderBuilder& emptyFiles(usize count);

    bool fileOfRawName(std::string_view folder, std::string_view bytes);
    bool symbolicLink(std::string_view name, const std::filesystem::path& target);
    bool linkedFolder(std::string_view name, const std::filesystem::path& target);

private:
    std::filesystem::path place(std::string_view name);

    std::filesystem::path m_path;
};

} // namespace gdl::test
