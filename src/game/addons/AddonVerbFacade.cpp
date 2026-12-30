#include "game/addons/AddonVerbFacade.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/BinaryOutputAdapter.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/AddonVerbRequestBuilder.h"
#include "game/addons/FindingLineBuilder.h"
#include "game/addons/VerbReportBuilder.h"

namespace gdl::game {

namespace {

constexpr std::string_view kKindSeparator = ",";

struct Judgement {
    AddonVerbResult result = AddonVerbResult::Failed;
    Finding closing;
    std::optional<AcceptedAddon> accepted;
};

constexpr int exitCodeOf(AddonVerbResult result) {
    switch (result) {
    case AddonVerbResult::Performed: return 0;
    case AddonVerbResult::Refused: return 1;
    case AddonVerbResult::Usage: return 2;
    case AddonVerbResult::Failed: break;
    }
    return 3;
}

RefusalValue numberValue(u64 number) {
    return {.form = RefusalValueForm::Integer, .integer = static_cast<s64>(number)};
}

RefusalValue wordValue(AddonWord word) {
    return {.form = RefusalValueForm::Word, .word = word};
}

RefusalValue textValue(std::string text) {
    return {.form = RefusalValueForm::Text, .text = std::move(text)};
}

std::string joinedKinds(const std::vector<std::string>& kinds) {
    std::string joined;
    for (const std::string& kind : kinds) {
        if (!joined.empty()) {
            joined += kKindSeparator;
        }
        joined += kind;
    }
    return joined;
}

std::array<RefusalValue, kMostAddonCodeValues> acceptedValues(const AcceptedAddon& accepted) {
    return {textValue(accepted.package),
            wordValue(accepted.packageClass),
            textValue(joinedKinds(accepted.kinds)),
            wordValue(accepted.saveEffect),
            numberValue(accepted.api),
            numberValue(accepted.draft),
            numberValue(accepted.parts),
            numberValue(accepted.bytes),
            numberValue(accepted.intakeRevision),
            accepted.packRevision ? numberValue(*accepted.packRevision) : RefusalValue{}};
}

std::optional<EscapedText> judgedPathOf(const AddonVerbRequest& request) {
    const auto kinds = AddonVerbFlyweight::verb(request.verb).arguments;
    for (usize place = 0; place < request.arguments.size(); ++place) {
        if (kinds[place] == AddonWordKind::Path) {
            return FileNameTextAdapter::fromBytes(request.arguments[place]);
        }
    }
    return std::nullopt;
}

AddonWord reasonOfCurrentException() {
    try {
        throw;
    } catch (const std::bad_alloc&) {
        return AddonWord::Memory;
    } catch (const std::exception& failure) {
        log::error("{}", failure.what());
    } catch (...) {
        log::error("unhandled exception");
    }
    return AddonWord::Internal;
}

Judgement failure(const EscapedText& path, AddonWord reason) {
    return {
        .result = AddonVerbResult::Failed,
        .closing = {.path = path, .code = AddonCode::CheckFailed, .values = {wordValue(reason)}},
        .accepted = std::nullopt};
}

Judgement usageFault(const AddonUsageFault& fault) {
    Finding closing{.code = AddonCode::CheckUsage};
    if (fault.argument) {
        closing.values.front() = textValue(FileNameTextAdapter::fromBytes(*fault.argument).text());
    }
    return {.result = AddonVerbResult::Usage, .closing = closing, .accepted = std::nullopt};
}

Judgement verdictOn(const EscapedText& path, const FindingListBuilder& findings,
                    std::optional<AcceptedAddon> accepted, std::optional<AddonCode> successCode) {
    if (const auto reason = findings.failureReason()) {
        return failure(path, *reason);
    }
    if (findings.verdict() == FindingVerdict::Refused) {
        return {.result = AddonVerbResult::Refused,
                .closing = {.path = path,
                            .code = AddonCode::CheckRefused,
                            .values = {numberValue(findings.errors())}},
                .accepted = std::nullopt};
    }
    if (!accepted || !successCode) {
        return failure(path, AddonWord::Internal);
    }
    return {.result = AddonVerbResult::Performed,
            .closing = {.path = path, .code = *successCode, .values = acceptedValues(*accepted)},
            .accepted = std::move(accepted)};
}

AddonVerbRequest withTheCommandsFault(const AddonVerbRequest& request,
                                      std::span<const AddonVerbBinding> commands) {
    const auto bound = std::ranges::find(commands, request.verb, &AddonVerbBinding::verb);
    if (request.fault || bound == commands.end()) {
        return request;
    }
    std::optional<AddonUsageFault> fault = bound->command.get().usageFault(request);
    if (!fault) {
        return request;
    }
    AddonVerbRequest faulty;
    faulty.verb = request.verb;
    if (fault->argument != request.report) {
        faulty.report = request.report;
    }
    faulty.fault = std::move(fault);
    return faulty;
}

Judgement judge(std::span<const AddonVerbBinding> commands, const AddonVerbRequest& request,
                const EscapedText& path, FindingListBuilder& findings) {
    const auto bound = std::ranges::find(commands, request.verb, &AddonVerbBinding::verb);
    if (bound == commands.end()) {
        return failure(path, AddonWord::Internal);
    }
    try {
        auto accepted = bound->command.get().perform(request, path, findings);
        return verdictOn(path, findings, std::move(accepted),
                         AddonVerbFlyweight::verb(request.verb).successCode);
    } catch (...) {
        const AddonWord reason = reasonOfCurrentException();
        return failure(path, findings.failureReason().value_or(reason));
    }
}

bool isWritten(const std::string& file, const VerbReport& report) {
    try {
        replaceTextFile(paths::fromUtf8(file), VerbReportBuilder::build(report));
        return true;
    } catch (const std::exception& failure) {
        log::error("{}", failure.what());
    }
    return false;
}

} // namespace

AddonVerbFacade::AddonVerbFacade(std::FILE* output, std::string gameVersion,
                                 std::span<const AddonVerbBinding> commands)
    : m_output(output), m_gameVersion(std::move(gameVersion)),
      m_commands(commands.begin(), commands.end()) {}

std::optional<AddonVerbAnswer> AddonVerbFacade::run(std::span<const std::string_view> words,
                                                    ProgramStart start) const {
    try {
        const auto request = AddonVerbRequestBuilder::build(words);
        if (!request) {
            return std::nullopt;
        }
        return start == ProgramStart::Sound
                   ? answer(withTheCommandsFault(*request, m_commands), start)
                   : answer(*request, start);
    } catch (...) {
        return answerWithoutJudging(reasonOfCurrentException());
    }
}

AddonVerbAnswer AddonVerbFacade::refuseWord(std::string_view unsoundWord,
                                            ProgramStart start) const {
    try {
        AddonVerbRequest refused;
        refused.fault = AddonUsageFault{.argument = std::string(unsoundWord)};
        return answer(refused, start);
    } catch (...) {
        return answerWithoutJudging(reasonOfCurrentException());
    }
}

AddonVerbAnswer AddonVerbFacade::answer(const AddonVerbRequest& request, ProgramStart start) const {
    const BinaryOutputAdapter binaryOutput(m_output);
    const std::optional<EscapedText> judgedPath = judgedPathOf(request);
    const EscapedText path = judgedPath.value_or(EscapedText::ofNoFile());
    FindingListBuilder findings(path);
    Judgement judgement;
    if (start == ProgramStart::Failed) {
        judgement = failure(path, AddonWord::Internal);
    } else if (request.fault) {
        judgement = usageFault(*request.fault);
    } else {
        judgement = judge(m_commands, request, path, findings);
    }

    std::vector<Finding> listed = findings.build();
    for (const Finding& finding : listed) {
        print(finding);
    }
    listed.push_back(judgement.closing);
    if (request.report && !isWritten(*request.report, {.verb = request.verb,
                                                       .gameVersion = m_gameVersion,
                                                       .result = judgement.result,
                                                       .firstError = findings.firstError(),
                                                       .judgedPath = judgedPath,
                                                       .findings = std::move(listed),
                                                       .accepted = judgement.accepted})) {
        judgement = failure(path, AddonWord::Report);
    }
    print(judgement.closing);

    const bool continues =
        judgement.result == AddonVerbResult::Performed && request.verb == AddonVerb::Run;
    return {.exitCode = exitCodeOf(judgement.result),
            .continuesAsGame = continues,
            .gameWords = continues ? request.gameWords : std::vector<std::string>{},
            .runnable = continues ? judgement.accepted.value().runnable : nullptr};
}

AddonVerbAnswer AddonVerbFacade::answerWithoutJudging(AddonWord reason) const noexcept {
    AddonVerbAnswer unjudged;
    unjudged.exitCode = exitCodeOf(AddonVerbResult::Failed);
    try {
        const BinaryOutputAdapter binaryOutput(m_output);
        print(failure(EscapedText::ofNoFile(), reason).closing);
    } catch (...) {
        return unjudged;
    }
    return unjudged;
}

void AddonVerbFacade::print(const Finding& finding) const {
    std::fputs(FindingLineBuilder::build(finding).c_str(), m_output);
}

} // namespace gdl::game
