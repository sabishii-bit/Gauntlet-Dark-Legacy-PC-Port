#pragma once

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FindingListBuilder.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"

namespace gdl::game {

using GameWordsJudge = std::function<std::string(std::span<const std::string_view>)>;

class AddonRunCommand final : public AddonVerbCommand {
public:
    AddonRunCommand(std::string gameVersion, GameWordsJudge faultOfTheGameWords);

    std::optional<AddonUsageFault> usageFault(const AddonVerbRequest& request) const override;
    std::optional<AddonVerbOutcome> perform(const AddonVerbRequest& request,
                                            const EscapedText& judgedPath,
                                            FindingListBuilder& findings) override;

private:
    std::string m_gameVersion;
    GameWordsJudge m_faultOfTheGameWords;
};

} // namespace gdl::game
