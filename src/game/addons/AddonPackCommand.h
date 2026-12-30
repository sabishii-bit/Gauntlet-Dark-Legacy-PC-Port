#pragma once

#include <optional>
#include <string>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FindingListBuilder.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"

namespace gdl::game {

class AddonPackCommand final : public AddonVerbCommand {
public:
    explicit AddonPackCommand(std::string gameVersion);

    std::optional<AddonUsageFault> usageFault(const AddonVerbRequest& request) const override;
    std::optional<AcceptedAddon> perform(const AddonVerbRequest& request,
                                         const EscapedText& judgedPath,
                                         FindingListBuilder& findings) override;

private:
    std::string m_gameVersion;
};

} // namespace gdl::game
