#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/packing/ProjectFolderIterator.h"

namespace gdl {

struct NamedPart {
    std::string name;
    std::string entry;
    FindingPlace place{};
};

struct PartSource {
    const ProjectFile* file = nullptr;
    std::optional<Finding> finding = std::nullopt;
};

class PartSourceRuleChain {
public:
    PartSourceRuleChain(const ProjectFolderListing& listing, EscapedText folderPath);
    PartSourceRuleChain(ProjectFolderListing&&, EscapedText) = delete;

    PartSource sourceOf(const NamedPart& part) const;

    std::vector<Finding> unnamedFiles(std::span<const std::string> partNames) const;
    std::vector<Finding> leftOutFiles(std::span<const std::string> partNames) const;

private:
    const ProjectFile* exactFile(std::string_view name) const;
    const ProjectFile* fileInAnotherCase(std::string_view name) const;
    bool isBehindALink(std::string_view name) const;
    bool isNamed(const ProjectFile& file, std::span<const std::string> partNames) const;
    Finding findingOnFile(const ProjectFile& file, AddonCode code) const;
    std::vector<Finding> unusedFiles(std::span<const std::string> partNames, AddonCode code) const;

    const ProjectFolderListing& m_listing;
    EscapedText m_folderPath;
};

} // namespace gdl
