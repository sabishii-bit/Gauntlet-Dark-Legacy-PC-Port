#include "engine/addons/store/StoreStepIterator.h"

#include <algorithm>
#include <array>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <ostream>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreSoundnessRuleChain.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

namespace gdl::test {

namespace {

using Complaints = std::vector<StoreComplaint>;

constexpr std::array<std::string_view, 17> kKindWords{
    "look",         "list",       "make-folder", "create",       "write",     "flush",
    "close",        "open",       "read",        "replace",      "move",      "remove",
    "flush-folder", "free-bytes", "take-lock",   "compare-lock", "probe-lock"};

constexpr std::array kTriedAgain{StoreCallKind::Create, StoreCallKind::Open, StoreCallKind::Replace,
                                 StoreCallKind::MoveToFreeName, StoreCallKind::Remove};
constexpr std::array kChanges{StoreCallKind::MakeFolder, StoreCallKind::Create,
                              StoreCallKind::Replace, StoreCallKind::MoveToFreeName,
                              StoreCallKind::Remove};
constexpr std::array<std::string_view, 3> kPendingNames{"index.json.new", "index.json.previous.new",
                                                        kDrawnArrival};
constexpr std::string_view kIndexName = "index.json";
constexpr std::string_view kMovesTo = " > ";

constexpr usize kTriesUntilTheEnd =
    1 + (StoreLimits::kLongestRefusalWait.count() / StoreLimits::kRefusalPause.count());

enum class Disturbance : u8 {
    None,
    StopBefore,
    StopWithin,
    StopAfter,
    RefuseToTheEnd,
    RefuseShortly
};

constexpr std::array<std::string_view, 6> kDisturbanceWords{
    "undisturbed", "stop before", "stop within", "stop after", "refusal of", "short refusal of"};

struct Step {
    Disturbance way = Disturbance::None;
    usize call = 0;
    usize times = 1;
};

std::string nameText(const std::filesystem::path& name) {
    const bool isArrival = name.parent_path() == "incoming" &&
                           StoreSoundnessRuleChain::isArrivalName(paths::utf8(name.filename()));
    return isArrival ? std::string(kDrawnArrival) : paths::genericUtf8(name);
}

std::string namesOf(const StoreCall& call) {
    const std::string name = nameText(call.name);
    return call.target ? std::format("{}{}{}", name, kMovesTo, nameText(*call.target)) : name;
}

std::string wordsOf(StoreCallKind kind, std::string_view names) {
    return std::format("{} {}", kKindWords.at(std::to_underlying(kind)), names);
}

std::string wordsOf(const Step& step, const std::vector<StoreCall>& calls) {
    const std::string_view way = kDisturbanceWords.at(std::to_underlying(step.way));
    if (step.way == Disturbance::None) {
        return std::string(way);
    }
    const StoreCall& call = calls.at(step.call);
    return std::format("{} call {}, {}", way, call.number, wordsOf(call.kind, namesOf(call)));
}

bool isAStop(Disturbance way) {
    return way == Disturbance::StopBefore || way == Disturbance::StopWithin ||
           way == Disturbance::StopAfter;
}

void plan(RecordingFileSystemProxy& disk, const Step& step) {
    const ChosenCall chosen{.nth = step.call + 1};
    switch (step.way) {
    case Disturbance::None: return;
    case Disturbance::StopBefore: disk.stopBefore(chosen); return;
    case Disturbance::StopWithin: disk.stopWithin(chosen); return;
    case Disturbance::StopAfter: disk.stopAfter(chosen); return;
    case Disturbance::RefuseToTheEnd:
    case Disturbance::RefuseShortly: disk.refuse(chosen, kPassingRefusal, step.times); return;
    }
}

struct Performance {
    StoreActEnd end;
    std::vector<StoreCall> calls;
    std::optional<std::string> thrown;
};

class StagedStore {
public:
    explicit StagedStore(const StoreLayout& layout)
        : m_scratch("store-steps"), m_root(m_scratch.path() / "store") {
        layout(m_root);
    }

    Performance perform(const StoreAct& act, const Step& step = {}) const {
        PlatformStoreFileSystemAdapter platform;
        RecordingFileSystemProxy disk(platform, m_root);
        plan(disk, step);
        StoreClockProxy clock;
        clock.setDay(kSampleDay);
        Performance performance;
        try {
            performance.end = act({.fileSystem = disk, .clock = clock, .root = m_root});
        } catch (const std::exception& thrown) {
            performance.thrown = thrown.what();
        }
        performance.calls = disk.calls();
        return performance;
    }

    StorePicture picture() const { return StorePicture::of(m_root); }

private:
    HostileFolderBuilder m_scratch;
    std::filesystem::path m_root;
};

std::vector<Step> stopsAt(const std::vector<StoreCall>& calls, OpeningStops stops) {
    std::vector<Step> steps;
    for (usize call = 0; call < calls.size() && stops != OpeningStops::None; ++call) {
        steps.push_back({.way = Disturbance::StopBefore, .call = call});
        if (stops == OpeningStops::BeforeEachCall) {
            continue;
        }
        if (calls.at(call).kind == StoreCallKind::Write) {
            steps.push_back({.way = Disturbance::StopWithin, .call = call});
        }
        steps.push_back({.way = Disturbance::StopAfter, .call = call});
    }
    return steps;
}

class StepJudge {
public:
    explicit StepJudge(const StoreActPlan& plan) : m_plan(plan) {}

    StepReport judge() {
        m_before = StagedStore(m_plan.lay).picture();
        m_listBefore = settledList(m_plan.lay);
        if (m_plan.layHalfway) {
            m_listHalfway = settledList(m_plan.layHalfway);
        }
        if (learnTheUndisturbedAct()) {
            learnThePublishedIndexes();
            judgeRun({});
            for (const Step& step : steps()) {
                ++m_report.runs;
                judgeRun(step);
            }
        }
        return std::move(m_report);
    }

private:
    void complain(const std::string& step, Complaints complaints) {
        for (StoreComplaint& complaint : complaints) {
            m_report.complaints.push_back({.step = step, .complaint = std::move(complaint)});
        }
    }

    void complainOfThrown(const std::string& step, const Performance& performance) {
        if (performance.thrown) {
            complain(step,
                     {{.question = StoreQuestion::NothingIsThrown, .about = *performance.thrown}});
        }
    }

    std::optional<ListedAddons> settledList(const StoreLayout& layout) const {
        const StagedStore store(layout);
        if (m_plan.open) {
            store.perform(m_plan.open);
        }
        return store.picture().list;
    }

    bool learnTheUndisturbedAct() {
        const StagedStore store(m_plan.lay);
        const Performance act = store.perform(m_plan.act);
        m_calls = act.calls;
        const std::string step(kDisturbanceWords.front());
        complainOfThrown(step, act);
        if (!act.thrown && !act.end.succeeds) {
            complain(step, {{.question = StoreQuestion::RefusalIsTold,
                             .about = "refused with " + act.end.code}});
        }
        complain(step, unplannedCalls());
        if (!m_report.complaints.empty()) {
            return false;
        }
        if (m_plan.open) {
            store.perform(m_plan.open);
        }
        m_listAfter = store.picture().list;
        return true;
    }

    Complaints unplannedCalls() const {
        std::vector<std::string> made;
        std::ranges::transform(m_calls, std::back_inserter(made), [](const StoreCall& call) {
            return wordsOf(call.kind, namesOf(call));
        });
        std::vector<std::string> planned;
        std::ranges::transform(
            m_plan.calls, std::back_inserter(planned),
            [](const PlannedCall& call) { return wordsOf(call.kind, call.names); });
        const auto [firstMade, firstPlanned] = std::ranges::mismatch(made, planned);
        if (firstMade == made.end() && firstPlanned == planned.end()) {
            return {};
        }
        return {{.question = StoreQuestion::CallsAreAsPlanned,
                 .about = std::format("call {} is <{}> and not <{}>",
                                      std::distance(made.begin(), firstMade) + 1,
                                      firstMade == made.end() ? "missing" : *firstMade,
                                      firstPlanned == planned.end() ? "nothing" : *firstPlanned)}};
    }

    void learnThePublishedIndexes() {
        for (usize call = 0; call < m_calls.size(); ++call) {
            if (m_calls.at(call).target != std::filesystem::path(kIndexName)) {
                continue;
            }
            const StagedStore store(m_plan.lay);
            store.perform(m_plan.act, {.way = Disturbance::StopAfter, .call = call});
            const StorePicture published = store.picture();
            if (published.index && published.list) {
                m_publishedIndexes.push_back(*published.index);
            }
        }
    }

    usize triesOf(const PlannedCall& call) const {
        const bool isTriedAgain = m_plan.patience == RefusalPatience::TriesAgain &&
                                  std::ranges::contains(kTriedAgain, call.kind);
        return call.tries.value_or(isTriedAgain ? kTriesUntilTheEnd : 1);
    }

    std::vector<Step> steps() const {
        std::vector<Step> steps = stopsAt(m_calls, OpeningStops::AtEachStep);
        for (usize call = 0; call < m_calls.size(); ++call) {
            const usize tries = triesOf(m_plan.calls.at(call));
            steps.push_back({.way = Disturbance::RefuseToTheEnd, .call = call, .times = tries});
            if (tries > 1) {
                steps.push_back(
                    {.way = Disturbance::RefuseShortly, .call = call, .times = tries - 1});
            }
        }
        return steps;
    }

    ListAfterwards listAfter(const Step& step) const {
        switch (step.way) {
        case Disturbance::None:
        case Disturbance::RefuseShortly: return ListAfterwards::AsAfter;
        case Disturbance::RefuseToTheEnd: return m_plan.calls.at(step.call).refused.list;
        case Disturbance::StopAfter: return m_plan.calls.at(step.call).afterStop;
        case Disturbance::StopBefore:
        case Disturbance::StopWithin: break;
        }
        return step.call == 0 ? ListAfterwards::AsBefore : m_plan.calls.at(step.call - 1).afterStop;
    }

    const std::optional<ListedAddons>& expectedList(ListAfterwards afterwards) const {
        switch (afterwards) {
        case ListAfterwards::AsBefore: return m_listBefore;
        case ListAfterwards::AsAfter: return m_listAfter;
        case ListAfterwards::Halfway: break;
        }
        return m_listHalfway;
    }

    void judgeRun(const Step& step) {
        const std::vector<StoreCall> opening = judgeFirstRound(step);
        if (isAStop(step.way)) {
            judgeStoppedOpenings(step, opening);
        }
    }

    std::vector<StoreCall> judgeFirstRound(const Step& step) {
        const std::string words = wordsOf(step, m_calls);
        const StagedStore store(m_plan.lay);
        const Performance act = store.perform(m_plan.act, step);
        const StorePicture stopped = store.picture();
        const ListAfterwards afterwards = listAfter(step);
        std::vector<StoreCall> opening;
        complainOfThrown(words, act);
        complain(words, StoreSoundnessRuleChain::afterStop(m_before, m_publishedIndexes, stopped));
        if (!isAStop(step.way)) {
            complain(words, afterAnswer(step, act, stopped));
        }
        if (m_plan.open) {
            opening = judgeOpening(words, store, afterwards);
        } else {
            complain(words, StoreSoundnessRuleChain::ofTheList(expectedList(afterwards), stopped));
        }
        judgeActAgain(words, store, afterwards);
        return opening;
    }

    std::vector<StoreCall> judgeOpening(const std::string& words, const StagedStore& store,
                                        ListAfterwards afterwards) {
        const Performance opening = store.perform(m_plan.open);
        const StorePicture opened = store.picture();
        complainOfThrown(words, opening);
        complain(words, StoreSoundnessRuleChain::afterOpening(m_before, m_plan.wish,
                                                              opening.end.succeeds, opened));
        complain(words, StoreSoundnessRuleChain::ofTheList(expectedList(afterwards), opened));
        complainOfThrown(words, store.perform(m_plan.open));
        complain(words, StoreSoundnessRuleChain::afterNextOpening(opened, store.picture()));
        return opening.calls;
    }

    void judgeStoppedOpenings(const Step& step, const std::vector<StoreCall>& opening) {
        for (const Step& openingStep : stopsAt(opening, m_plan.openingStops)) {
            ++m_report.openingRuns;
            const std::string both =
                std::format("{}; then in the opening {}", wordsOf(step, m_calls),
                            wordsOf(openingStep, opening));
            const StagedStore store(m_plan.lay);
            store.perform(m_plan.act, step);
            complainOfThrown(both, store.perform(m_plan.open, openingStep));
            judgeOpening(both, store, listAfter(step));
        }
    }

    void judgeActAgain(const std::string& words, const StagedStore& store,
                       ListAfterwards afterwards) {
        const bool isAlreadyDone = afterwards == ListAfterwards::AsAfter;
        const Performance again = store.perform(m_plan.act);
        complainOfThrown(words, again);
        if (m_plan.open) {
            complainOfThrown(words, store.perform(m_plan.open));
        }
        complain(words, StoreSoundnessRuleChain::afterActAgain(
                            again.end.succeeds || (isAlreadyDone && !m_plan.canBeRepeated),
                            m_listAfter.value_or(ListedAddons{}), store.picture()));
    }

    Complaints afterAnswer(const Step& step, const Performance& act,
                           const StorePicture& now) const {
        Complaints complaints;
        if (step.way == Disturbance::RefuseShortly && !act.end.succeeds) {
            complaints.push_back(
                {.question = StoreQuestion::ShortRefusalIsOutlasted,
                 .about = std::format("{} refusals end with {}", step.times, act.end.code)});
        }
        if (step.way == Disturbance::RefuseToTheEnd) {
            askForTheRefusal(complaints, step, act);
            askForNewPendingIndexes(complaints, now);
        }
        if (act.end.indexInMemory && act.end.indexInMemory != now.index) {
            complaints.push_back(
                {.question = StoreQuestion::MemoryMeetsTheDisk, .about = *act.end.indexInMemory});
        }
        return complaints;
    }

    void askForTheRefusal(Complaints& complaints, const Step& step, const Performance& act) const {
        const PlannedRefusalEnd& planned = m_plan.calls.at(step.call).refused;
        if (act.end.succeeds != planned.succeeds || act.end.code != planned.code) {
            complaints.push_back(
                {.question = StoreQuestion::RefusalIsTold,
                 .about = std::format("{} with <{}> and not {} with <{}>",
                                      act.end.succeeds ? "done" : "refused", act.end.code,
                                      planned.succeeds ? "done" : "refused", planned.code)});
        }
        if (!planned.endsTheAct) {
            return;
        }
        const StoreCall& refused = act.calls.at(step.call);
        const auto isRefusedCall = [&](const StoreCall& call) {
            return call.kind == refused.kind && call.name == refused.name &&
                   call.result == StoreCallResult::Refused;
        };
        for (const StoreCall& call :
             std::ranges::find_last_if(act.calls, isRefusedCall) | std::views::drop(1)) {
            if (isALaterChange(call, step.call)) {
                complaints.push_back({.question = StoreQuestion::RefusalEndsTheAct,
                                      .about = wordsOf(call.kind, namesOf(call))});
            }
        }
    }

    bool isALaterChange(const StoreCall& call, usize refused) const {
        const std::string names = namesOf(call);
        const bool cleansUp =
            call.kind == StoreCallKind::Remove && std::ranges::contains(kPendingNames, names);
        return !cleansUp && std::ranges::contains(kChanges, call.kind) &&
               std::ranges::any_of(m_plan.calls | std::views::drop(refused + 1),
                                   [&](const PlannedCall& later) {
                                       return later.kind == call.kind && later.names == names;
                                   });
    }

    void askForNewPendingIndexes(Complaints& complaints, const StorePicture& now) const {
        for (const SnapshotEntry& entry : now.folder.entries) {
            const std::string name = nameText(entry.name);
            if (name != kDrawnArrival && std::ranges::contains(kPendingNames, name) &&
                !std::ranges::contains(m_before.folder.entries, entry.name, &SnapshotEntry::name)) {
                complaints.push_back({.question = StoreQuestion::NothingIsPending, .about = name});
            }
        }
    }

    const StoreActPlan& m_plan;
    StepReport m_report;
    StorePicture m_before;
    std::optional<ListedAddons> m_listBefore;
    std::optional<ListedAddons> m_listAfter;
    std::optional<ListedAddons> m_listHalfway;
    std::vector<StoreCall> m_calls;
    std::vector<std::string> m_publishedIndexes;
};

} // namespace

std::ostream& operator<<(std::ostream& out, const StepComplaint& complaint) {
    return out << complaint.step << ": " << complaint.complaint;
}

StepReport StoreStepIterator::iterate(const StoreActPlan& plan) {
    return StepJudge(plan).judge();
}

} // namespace gdl::test
