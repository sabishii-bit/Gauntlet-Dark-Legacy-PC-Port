#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/DefinitionSiteBuilder.h"
#include "engine/addons/package/ManifestBuilder.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/Types.h"

namespace gdl {

struct ProjectDefinition {
    std::vector<Finding> findings;
    std::vector<Finding> unknownNames;
    std::optional<Finding> sizeFinding = std::nullopt;
    std::string text;
};

class ProjectDefinitionFacade {
public:
    ProjectDefinitionFacade(const SourceManifest& source, const ManifestRuleSet& rules,
                            EscapedText folderPath);
    ProjectDefinitionFacade(SourceManifest&&, const ManifestRuleSet&, EscapedText) = delete;

    std::vector<usize> partsInPackageOrder() const;
    std::optional<ProjectDefinition> read(usize part, const ProjectFile& file) const;

private:
    std::optional<Finding> sizeFindingOf(usize part, u64 bytes) const;

    const SourceManifest& m_source;
    ManifestRuleSet m_rules;
    EscapedText m_folderPath;
    DefinitionSiteBuilder m_sites;
    std::vector<std::string> m_palette;
};

} // namespace gdl
