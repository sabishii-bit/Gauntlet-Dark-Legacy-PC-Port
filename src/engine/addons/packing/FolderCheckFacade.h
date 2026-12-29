#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/addons/package/SourceTextFacade.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/PartSourceRuleChain.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl {

class FolderCheckFacade {
public:
    static FolderPackResult check(const FolderPackRequest& request);

private:
    struct ManifestFinding {
        SourcePosition position;
        Finding finding;
    };

    explicit FolderCheckFacade(const FolderPackRequest& request);
    GDL_NON_COPYABLE_NON_MOVABLE(FolderCheckFacade);
    ~FolderCheckFacade() = default;

    void readManifest();
    void matchParts();
    void judgeManifestSize();
    void judgeClass();
    void readDefinitions();
    FolderPackResult conclude();

    void addToManifest(const PackageRefusal& refusal);
    bool isRefusedAt(const SourcePosition& position) const;

    const FolderPackRequest& m_request;
    ProjectFolderListing m_listing;
    PartSourceRuleChain m_sources;
    std::vector<u8> m_manifestBytes;
    std::unique_ptr<SourceManifest> m_manifest;
    SourceVerdict m_verdict;
    bool m_paletteIsInDoubt = false;
    std::vector<const ProjectFile*> m_files;

    std::vector<ManifestFinding> m_ofTheManifest;
    std::vector<Finding> m_ofUnnamedFiles;
    std::optional<Finding> m_ofTheClass;
    std::vector<Finding> m_ofDefinitions;
    std::vector<Finding> m_ofUnknownNames;
    std::vector<Finding> m_notes;
};

} // namespace gdl
