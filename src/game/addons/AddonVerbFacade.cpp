#include "game/addons/AddonVerbFacade.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Log.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/BinaryOutputAdapter.h"
#include "engine/platform/DurableFileAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/Paths.h"
#include "engine/platform/SystemRefusal.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/AddonVerbRequestBuilder.h"
#include "game/addons/FindingLineBuilder.h"
#include "game/addons/OutputPlaceRuleChain.h"
#include "game/addons/VerbReportBuilder.h"

#ifndef _WIN32
#include <csignal>
#endif

namespace gdl::game {

namespace {

constexpr std::string_view kKindSeparator = ",";

struct Judgement {
    AddonVerbResult result = AddonVerbResult::Failed;
    Finding closing;
    std::optional<AddonVerbOutcome> outcome;
};

using SignalHandler = void (*)(int);

#ifdef _WIN32
SignalHandler ignoreClosedPipes() {
    return nullptr;
}

void restorePipeSignal(SignalHandler /*previous*/) {}
#else
SignalHandler ignoreClosedPipes() {
    return std::signal(SIGPIPE, SIG_IGN);
}

void restorePipeSignal(SignalHandler previous) {
    if (previous != SIG_ERR) {
        std::signal(SIGPIPE, previous);
    }
}
#endif

class PipeSignalMemento {
public:
    PipeSignalMemento() : m_previous(ignoreClosedPipes()) {}
    ~PipeSignalMemento() { restorePipeSignal(m_previous); }
    GDL_NON_COPYABLE_NON_MOVABLE(PipeSignalMemento);

private:
    SignalHandler m_previous;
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
        .outcome = std::nullopt};
}

Judgement usageFault(const AddonUsageFault& fault) {
    Finding closing{.code = AddonCode::CheckUsage};
    if (fault.argument) {
        closing.values.front() = textValue(FileNameTextAdapter::fromBytes(*fault.argument).text());
    }
    return {.result = AddonVerbResult::Usage, .closing = closing, .outcome = std::nullopt};
}

std::optional<PackageId> packageOf(const StoreOutcome& outcome) {
    if (const auto* change = std::get_if<StoreChange>(&outcome)) {
        return change->package;
    }
    if (const auto* written = std::get_if<StoreExport>(&outcome)) {
        return written->package;
    }
    return std::nullopt;
}

Finding successOf(const EscapedText& path, const AddonVerbOutcome& outcome) {
    if (const auto* accepted = std::get_if<AcceptedAddon>(&outcome)) {
        return {
            .path = path, .code = AddonCode::CheckAccepted, .values = acceptedValues(*accepted)};
    }
    const auto package = packageOf(std::get<StoreOutcome>(outcome));
    return {.code = AddonCode::StoreDone,
            .values = {package ? textValue(packageIdText(*package)) : RefusalValue{}}};
}

Judgement verdictOn(const EscapedText& path, const FindingListBuilder& findings,
                    std::optional<AddonVerbOutcome> outcome, AddonCode successCode) {
    if (const auto reason = findings.failureReason()) {
        return failure(path, *reason);
    }
    if (findings.verdict() == FindingVerdict::Refused) {
        return {.result = AddonVerbResult::Refused,
                .closing = {.path = path,
                            .code = AddonCode::CheckRefused,
                            .values = {numberValue(findings.errors())}},
                .outcome = std::nullopt};
    }
    if (!outcome) {
        return failure(path, AddonWord::Internal);
    }
    Finding closing = successOf(path, *outcome);
    if (closing.code != successCode) {
        return failure(path, AddonWord::Internal);
    }
    return {.result = AddonVerbResult::Performed,
            .closing = std::move(closing),
            .outcome = std::move(outcome)};
}

AddonVerbRequest withoutAReportInTheStore(AddonVerbRequest request,
                                          const OutputPlaceRuleChain& places) {
    if (!request.report || !places.refuses(paths::fromUtf8(*request.report))) {
        return request;
    }
    AddonVerbRequest faulty;
    faulty.verb = request.verb;
    faulty.fault = request.fault ? std::move(request.fault)
                                 : AddonUsageFault{.argument = std::move(request.report)};
    return faulty;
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
        auto outcome = bound->command.get().perform(request, path, findings);
        return verdictOn(path, findings, std::move(outcome),
                         AddonVerbFlyweight::verb(request.verb).successCode);
    } catch (...) {
        const AddonWord reason = reasonOfCurrentException();
        return failure(path, findings.failureReason().value_or(reason));
    }
}

bool changesFiles(AddonVerb verb) {
    return verb == AddonVerb::Pack || verb == AddonVerb::Export ||
           AddonVerbFlyweight::verb(verb).store == AddonStoreUse::Write;
}

bool canTakeAReport(const std::string& file) {
    try {
        const std::filesystem::path report = paths::fromUtf8(file);
        if (FilePresenceAdapter::look(report).presence == FilePresence::Folder) {
            log::error("the report {} cannot take the place of a folder", file);
            return false;
        }
        std::filesystem::path part = report;
        part +=
            std::format(".{}.0.tmp", std::chrono::steady_clock::now().time_since_epoch().count());
        const FileChange made = DurableFileAdapter::create(part).change;
        const FileChange tried = made.isDone() ? FileMoveAdapter::remove(part) : made;
        if (tried.isDone()) {
            return true;
        }
        log::error("no report can be written to {}: system error {}", file,
                   tried.refusal.value_or(SystemRefusal{}).number);
    } catch (const std::exception& failure) {
        log::error("{}", failure.what());
    }
    return false;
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
                                 std::span<const AddonVerbBinding> commands,
                                 OutputPlaceRuleChain places)
    : m_output(output), m_gameVersion(std::move(gameVersion)),
      m_commands(commands.begin(), commands.end()), m_places(std::move(places)) {}

std::optional<AddonVerbAnswer> AddonVerbFacade::run(std::span<const std::string_view> words,
                                                    ProgramStart start) const {
    try {
        std::optional<AddonVerbRequest> built = AddonVerbRequestBuilder::build(words);
        if (!built) {
            return std::nullopt;
        }
        const AddonVerbRequest request = withoutAReportInTheStore(std::move(*built), m_places);
        return start == ProgramStart::Sound
                   ? answer(withTheCommandsFault(request, m_commands), start)
                   : answer(request, start);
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
    const PipeSignalMemento pipeSignal;
    const BinaryOutputAdapter binaryOutput(m_output);
    const std::optional<EscapedText> judgedPath = judgedPathOf(request);
    const EscapedText path = judgedPath.value_or(EscapedText::ofNoFile());
    FindingListBuilder findings(path);
    std::optional<std::string> report = request.report;
    Judgement judgement;
    if (start == ProgramStart::Failed) {
        judgement = failure(path, AddonWord::Internal);
    } else if (request.fault) {
        judgement = usageFault(*request.fault);
    } else if (report && changesFiles(request.verb) && !canTakeAReport(*report)) {
        judgement = failure(path, AddonWord::Report);
        report.reset();
    } else {
        judgement = judge(m_commands, request, path, findings);
    }

    std::vector<Finding> listed = findings.build();
    for (const Finding& finding : listed) {
        print(finding);
    }
    listed.push_back(judgement.closing);
    if (report && !isWritten(*report, {.verb = request.verb,
                                       .gameVersion = m_gameVersion,
                                       .result = judgement.result,
                                       .firstError = findings.firstError(),
                                       .judgedPath = judgedPath,
                                       .findings = std::move(listed),
                                       .outcome = judgement.outcome})) {
        judgement = failure(path, AddonWord::Report);
    }
    print(judgement.closing);
    noteLostLines();

    const bool continues =
        judgement.result == AddonVerbResult::Performed && request.verb == AddonVerb::Run;
    return {.exitCode = exitCodeOf(judgement.result),
            .continuesAsGame = continues,
            .gameWords = continues ? request.gameWords : std::vector<std::string>{},
            .runnable =
                continues ? std::get<AcceptedAddon>(judgement.outcome.value()).runnable : nullptr};
}

AddonVerbAnswer AddonVerbFacade::answerWithoutJudging(AddonWord reason) const noexcept {
    AddonVerbAnswer unjudged;
    unjudged.exitCode = exitCodeOf(AddonVerbResult::Failed);
    try {
        const PipeSignalMemento pipeSignal;
        const BinaryOutputAdapter binaryOutput(m_output);
        print(failure(EscapedText::ofNoFile(), reason).closing);
        noteLostLines();
    } catch (...) {
        return unjudged;
    }
    return unjudged;
}

void AddonVerbFacade::print(const Finding& finding) const {
    std::fputs(FindingLineBuilder::build(finding).c_str(), m_output);
}

void AddonVerbFacade::noteLostLines() const {
    if (std::fflush(m_output) != 0 || std::ferror(m_output) != 0) {
        log::warn("not every line of the add-on verb could be written to standard output");
    }
}

} // namespace gdl::game
