#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/OutputPlaceRuleChain.h"

namespace gdl::game {

class AddonPackCommand final : public AddonVerbCommand {
public:
    AddonPackCommand(std::string gameVersion, OutputPlaceRuleChain places,
                     std::shared_ptr<StoreFileSystem> fileSystem =
                         std::make_shared<PlatformStoreFileSystemAdapter>());

    std::optional<AddonUsageFault> usageFault(const AddonVerbRequest& request) const override;
    std::optional<AddonVerbOutcome> perform(const AddonVerbRequest& request,
                                            const EscapedText& judgedPath,
                                            FindingListBuilder& findings) override;

private:
    FileChange publish(const std::filesystem::path& target, std::span<const u8> image) const;

    std::string m_gameVersion;
    OutputPlaceRuleChain m_places;
    std::shared_ptr<StoreFileSystem> m_fileSystem;
};

} // namespace gdl::game
