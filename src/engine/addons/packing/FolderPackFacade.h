#pragma once

#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/addons/packing/PartSourceRuleChain.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl {

struct FolderPackRequest {
    std::filesystem::path folder;
    EscapedText folderPath;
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
    void buildImage();
    void judgeImage();

    void judgeManifestSize();
    void refuseTheLength();
    std::vector<std::string_view> partNames() const;

    bool isSound() const noexcept;
    void add(const PackageRefusal& refusal);

    const FolderPackRequest& m_request;
    ProjectFolderListing m_listing;
    PartSourceRuleChain m_sources;
    std::unique_ptr<SourceManifest> m_manifest;
    std::vector<PartInWork> m_parts;
    u64 m_packedBytes = 0;
    FolderPackResult m_result;
};

} // namespace gdl
