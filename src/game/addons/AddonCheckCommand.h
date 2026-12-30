#pragma once

#include <functional>
#include <optional>
#include <string>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIntakeFacade.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"

namespace gdl::game {

using PackageIntake = std::function<IntakeResult(const IntakeRequest&)>;

class AddonCheckCommand final : public AddonVerbCommand {
public:
    explicit AddonCheckCommand(std::string gameVersion,
                               PackageIntake intake = &PackageIntakeFacade::read);

    std::optional<AddonUsageFault> usageFault(const AddonVerbRequest& request) const override;
    std::optional<AddonVerbOutcome> perform(const AddonVerbRequest& request,
                                            const EscapedText& judgedPath,
                                            FindingListBuilder& findings) override;

private:
    std::string m_gameVersion;
    PackageIntake m_intake;
};

} // namespace gdl::game
