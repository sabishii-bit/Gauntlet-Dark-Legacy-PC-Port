#include "engine/platform/FolderAncestryVisitor.h"

#include <optional>
#include <system_error>
#include <utility>

#ifndef _WIN32
#include <limits>
#endif

namespace gdl {

namespace {

constexpr usize kDriveNameLength = 2;
#ifdef _WIN32
constexpr usize kUnreachablePathLength = 260;
#else
constexpr usize kUnreachablePathLength = std::numeric_limits<usize>::max();
#endif

std::optional<std::filesystem::path> nearestStandingPlace(const std::filesystem::path& path) {
    std::error_code refused;
    const std::filesystem::path full = std::filesystem::absolute(path, refused);
    std::filesystem::path place = std::filesystem::weakly_canonical(full, refused);
    if (refused || place.native().size() >= kUnreachablePathLength) {
        return std::nullopt;
    }
    while (place.has_relative_path() && std::filesystem::symlink_status(place, refused).type() ==
                                            std::filesystem::file_type::not_found) {
        place = place.parent_path();
    }
    place = std::filesystem::canonical(place, refused);
    return refused ? std::nullopt : std::optional(std::move(place));
}

bool isNetworkName(const std::filesystem::path& place) {
    return !place.has_relative_path() && place.root_name().native().size() > kDriveNameLength;
}

} // namespace

FolderAncestryVisitor::FolderAncestryVisitor(std::filesystem::path folder)
    : m_folder(std::move(folder)) {}

FolderAncestry FolderAncestryVisitor::visit(const std::filesystem::path& path) const {
    std::error_code refused;
    std::optional<std::filesystem::path> place = nearestStandingPlace(path);
    if (!place.has_value() || !std::filesystem::is_directory(m_folder, refused)) {
        return FolderAncestry::CannotTell;
    }
    std::filesystem::path step = std::move(*place);
    while (!isNetworkName(step)) {
        const bool isTheFolder = std::filesystem::equivalent(step, m_folder, refused);
        if (refused) {
            return FolderAncestry::CannotTell;
        }
        if (isTheFolder) {
            return FolderAncestry::Inside;
        }
        if (!step.has_relative_path()) {
            return FolderAncestry::Outside;
        }
        step = step.parent_path();
    }
    return FolderAncestry::Outside;
}

} // namespace gdl
