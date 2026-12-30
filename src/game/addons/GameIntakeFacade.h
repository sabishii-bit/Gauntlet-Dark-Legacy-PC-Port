#pragma once

#include <filesystem>
#include <string_view>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/catalog/AddonKindCheckComposite.h"
#include "game/addons/catalog/StageListCheckStrategy.h"

namespace gdl::game {

class GameIntakeFacade {
public:
    explicit GameIntakeFacade(std::string_view gameVersion);
    GDL_NON_COPYABLE_NON_MOVABLE(GameIntakeFacade);
    ~GameIntakeFacade() = default;

    IntakeTables tables();
    FolderPackResult checkFolder(const std::filesystem::path& folder, const EscapedText& folderPath,
                                 FindingListBuilder& findings);
    AcceptedAddon factsOf(const AcceptedPackage& package, u64 fileBytes) const;
    const StageListCheckStrategy& stageLists() const noexcept;

private:
    VersionNumbers m_gameVersion;
    PackageKindCatalog m_kinds;
    AddonKindCheckComposite m_checks;
};

} // namespace gdl::game
