#pragma once

#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/OutputPlaceRuleChain.h"

namespace gdl::game {

enum class ProgramStart : u8 { Sound, Failed };

struct AddonVerbBinding {
    AddonVerb verb = AddonVerb::Check;
    std::reference_wrapper<AddonVerbCommand> command;
};

struct AddonVerbAnswer {
    int exitCode = 0;
    bool continuesAsGame = false;
    std::vector<std::string> gameWords;
    std::shared_ptr<const RunnableAddon> runnable = nullptr;
};

class AddonVerbFacade {
public:
    AddonVerbFacade(std::FILE* output, std::string gameVersion,
                    std::span<const AddonVerbBinding> commands, OutputPlaceRuleChain places);

    std::optional<AddonVerbAnswer> run(std::span<const std::string_view> words,
                                       ProgramStart start) const;
    AddonVerbAnswer refuseWord(std::string_view unsoundWord, ProgramStart start) const;

private:
    AddonVerbAnswer answer(const AddonVerbRequest& request, ProgramStart start) const;
    AddonVerbAnswer answerWithoutJudging(AddonWord reason) const noexcept;
    void print(const Finding& finding) const;
    void noteLostLines() const;

    std::FILE* m_output;
    std::string m_gameVersion;
    std::vector<AddonVerbBinding> m_commands;
    OutputPlaceRuleChain m_places;
};

} // namespace gdl::game
