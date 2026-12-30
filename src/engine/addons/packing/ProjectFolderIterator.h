#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/core/Types.h"

namespace gdl {

inline constexpr std::string_view kProjectManifestName = "addon.json";

struct ProjectFile {
    std::string name;
    std::filesystem::path path;
};

struct ProjectFolderListing {
    std::vector<ProjectFile> files;
    std::vector<std::string> links;
    std::vector<Finding> findings;
    bool complete = false;
};

class ProjectFolderIterator {
public:
    static ProjectFolderListing list(const std::filesystem::path& folder,
                                     const EscapedText& folderPath);

private:
    struct UnreadableEntry {
        std::string name;
        s32 systemError = 0;
    };

    explicit ProjectFolderIterator(const std::filesystem::path& folder);

    bool goesOn() const noexcept;
    void visitNextFolder();
    void visitEntry(const std::string& folderName, const std::filesystem::directory_entry& entry);

    bool hasTooManyEntries() const noexcept;
    ProjectFolderListing listing(const EscapedText& folderPath);
    std::vector<Finding> entryFindings(const EscapedText& folderPath) const;

    usize m_entries = 0;
    std::vector<ProjectFile> m_waitingFolders;
    std::vector<ProjectFile> m_files;
    std::vector<std::string> m_links;
    std::vector<UnreadableEntry> m_unreadable;
};

} // namespace gdl
