#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/DefinitionSiteBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/addons/packing/PartSourceRuleChain.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl {

struct FolderPackRequest {
    std::filesystem::path folder;
    std::string folderPath;
    u64 mostFileBytes = PackageLimits::kMostImportedBytes;
    IntakeTables tables;
};

struct FolderPackResult {
    std::vector<Finding> findings;
    std::vector<u8> image;
    std::unique_ptr<AcceptedPackage> accepted;
};

class FolderPackFacade {
public:
    static constexpr u32 kPackRevision = 1;

    static FolderPackResult pack(const FolderPackRequest& request);

private:
    struct PartInWork {
        std::string_view name;
        const ProjectFile* file = nullptr;
        std::vector<u8> body;
    };

    explicit FolderPackFacade(const FolderPackRequest& request);
    GDL_NON_COPYABLE_NON_MOVABLE(FolderPackFacade);
    ~FolderPackFacade() = default;

    void readManifest();
    void matchParts();
    void readDefinitions();
    void readDefinition(PartInWork& part, const DefinitionSite& site,
                        const DefinitionSiteBuilder& sites, std::vector<Finding>& unknownNames);
    void buildImage();
    void judgeImage();

    std::optional<std::vector<u8>> readSource(const ProjectFile& file, u64 mostBytes);
    void judgeManifestSize();
    void judgeDefinitionSize(usize part);
    void refuseTheLength();
    std::vector<std::string_view> partNames() const;
    std::vector<usize> partsInPackageOrder() const;

    bool isSound() const noexcept;
    void add(const PackageRefusal& refusal);
    void add(const RefusalObserver& observer, const std::optional<PackageRefusal>& failure);
    Finding findingOnFile(const ProjectFile& file, AddonCode code) const;

    const FolderPackRequest& m_request;
    ProjectFolderListing m_listing;
    PartSourceRuleChain m_sources;
    std::unique_ptr<SourceManifest> m_manifest;
    std::vector<PartInWork> m_parts;
    u64 m_packedBytes = 0;
    FolderPackResult m_result;
};

} // namespace gdl
