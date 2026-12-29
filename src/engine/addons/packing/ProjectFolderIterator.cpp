#include "engine/addons/packing/ProjectFolderIterator.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

constexpr char kHiddenMark = '.';

struct NamedFinding {
    std::string name;
    Finding finding;
};

s32 systemErrorOf(const std::error_code& error) {
    return error.default_error_condition().value();
}

RefusalValue integer(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

std::string pathInFolder(std::string_view folderPath, std::string_view name) {
    return name.empty() ? std::string(folderPath)
                        : FindingPlaceAdapter::fileInFolder(folderPath,
                                                            FileNameTextAdapter::fromBytes(name));
}

Finding linkFinding(std::string_view folderPath, std::string_view name) {
    return Finding{.path = pathInFolder(folderPath, name),
                   .code = AddonCode::PackLink,
                   .values = {RefusalValue{.form = RefusalValueForm::Text,
                                           .text = FileNameTextAdapter::fromBytes(name)}}};
}

} // namespace

ProjectFolderListing ProjectFolderIterator::list(const std::filesystem::path& folder,
                                                 std::string_view folderPath) {
    ProjectFolderIterator walk(folder);
    while (walk.goesOn()) {
        walk.visitNextFolder();
    }
    return walk.listing(folderPath);
}

ProjectFolderIterator::ProjectFolderIterator(const std::filesystem::path& folder)
    : m_waitingFolders{ProjectFile{.name = {}, .path = folder}} {}

bool ProjectFolderIterator::goesOn() const noexcept {
    return !m_waitingFolders.empty() && !hasTooManyEntries();
}

bool ProjectFolderIterator::hasTooManyEntries() const noexcept {
    return m_entries > PackageLimits::kMostFolderEntries;
}

void ProjectFolderIterator::visitNextFolder() {
    const ProjectFile folder = std::move(m_waitingFolders.back());
    m_waitingFolders.pop_back();
    std::error_code error;
    const std::filesystem::directory_iterator end;
    for (std::filesystem::directory_iterator entry(folder.path, error); !error && entry != end;
         entry.increment(error)) {
        ++m_entries;
        if (hasTooManyEntries()) {
            return;
        }
        visitEntry(folder.name, *entry);
    }
    if (error) {
        m_unreadable.push_back({.name = folder.name, .systemError = systemErrorOf(error)});
    }
}

void ProjectFolderIterator::visitEntry(const std::string& folderName,
                                       const std::filesystem::directory_entry& entry) {
    std::string name = FileNameTextAdapter::utf8Of(entry.path().filename());
    if (name.starts_with(kHiddenMark)) {
        return;
    }
    if (!folderName.empty()) {
        name = folderName + '/' + name;
    }
    std::error_code error;
    const std::filesystem::file_type type = entry.symlink_status(error).type();
    if (error) {
        m_unreadable.push_back({.name = std::move(name), .systemError = systemErrorOf(error)});
    } else if (type == std::filesystem::file_type::regular) {
        m_files.push_back({.name = std::move(name), .path = entry.path()});
    } else if (type == std::filesystem::file_type::directory) {
        m_waitingFolders.push_back({.name = std::move(name), .path = entry.path()});
    } else {
        m_links.push_back(std::move(name));
    }
}

ProjectFolderListing ProjectFolderIterator::listing(std::string_view folderPath) {
    ProjectFolderListing result;
    if (hasTooManyEntries()) {
        result.findings.push_back(Finding{.path = std::string(folderPath),
                                          .code = AddonCode::PackTooManyFiles,
                                          .values = {integer(static_cast<s64>(m_entries))}});
        return result;
    }
    result.findings = entryFindings(folderPath);
    result.complete = m_unreadable.empty();
    if (!result.complete) {
        return result;
    }
    std::ranges::sort(m_files, {}, &ProjectFile::name);
    std::ranges::sort(m_links);
    result.files = std::move(m_files);
    result.links = std::move(m_links);
    if (!std::ranges::binary_search(result.files, kProjectManifestName, {}, &ProjectFile::name)) {
        result.findings.push_back(
            Finding{.path = std::string(folderPath), .code = AddonCode::PackNoManifest});
    }
    return result;
}

std::vector<Finding> ProjectFolderIterator::entryFindings(std::string_view folderPath) const {
    std::vector<NamedFinding> named;
    named.reserve(m_links.size() + m_unreadable.size());
    for (const std::string& link : m_links) {
        named.push_back({.name = link, .finding = linkFinding(folderPath, link)});
    }
    for (const UnreadableEntry& entry : m_unreadable) {
        named.push_back({.name = entry.name,
                         .finding = Finding{.path = pathInFolder(folderPath, entry.name),
                                            .code = AddonCode::FileUnreadable,
                                            .values = {integer(entry.systemError)}}});
    }
    std::ranges::sort(named, {}, &NamedFinding::name);

    std::vector<Finding> findings;
    findings.reserve(named.size());
    for (NamedFinding& each : named) {
        findings.push_back(std::move(each.finding));
    }
    return findings;
}

} // namespace gdl
