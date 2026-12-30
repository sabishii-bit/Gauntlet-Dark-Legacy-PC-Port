#include <algorithm>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreSoundnessRuleChain.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"

using namespace gdl;
using test::kDrawnArrival;
using test::ListAfterwards;
using test::OpeningStops;
using test::PlannedCall;
using test::SampleEntry;
using test::SamplePackage;
using test::StepComplaint;
using test::StepReport;
using test::StoreActEnd;
using test::StoreActPlan;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::StoreQuestion;
using test::StoreStage;
using test::StoreStepIterator;

namespace {

using Questions = std::set<StoreQuestion>;

const std::vector<StepComplaint> kNoComplaints;

const SamplePackage& walk() {
    static const SamplePackage kPackage = SamplePackage::of("walk");
    return kPackage;
}

std::string indexWith(bool enabled) {
    SampleEntry entry(walk());
    entry.enabled = enabled;
    const std::vector<SampleEntry> entries{entry};
    return StoreFolderBuilder::indexText(entries);
}

std::string emptyIndex() {
    return StoreFolderBuilder::indexText({});
}

std::vector<u8> bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

Questions questionsOf(const StepReport& report) {
    Questions questions;
    for (const StepComplaint& complaint : report.complaints) {
        questions.insert(complaint.complaint.question);
    }
    return questions;
}

struct WritingHabits {
    bool triesAgain = true;
    bool stopsAtARefusal = true;
    bool cleansUp = true;
    bool tellsARefusal = true;
    bool writesInPlace = false;
    bool forgetsToGoBack = false;
};

bool writeWhole(const StoreFolderFacade& folder, const RefusalRetryStrategy& tries,
                const StoreFilePlace& place, std::string_view text) {
    const StoreFileCreation created = tries.run([&] { return folder.create(place); });
    if (created.file == nullptr) {
        return false;
    }
    const bool isWritten = created.file->write(bytesOf(text)).isDone();
    const bool isFlushed = isWritten && created.file->flush().isDone();
    return created.file->close().isDone() && isFlushed;
}

bool publish(const StoreStage& stage, std::string_view text, const WritingHabits& habits = {}) {
    const StoreFolderFacade folder(stage.fileSystem, stage.root);
    const RefusalRetryStrategy tries(stage.clock, habits.triesAgain ? RefusalPatience::TriesAgain
                                                                    : RefusalPatience::FinalAtOnce);
    const IndexFile written = habits.writesInPlace ? IndexFile::Current : IndexFile::Pending;
    const FileChange cleared = tries.run([&] { return folder.remove(written); });
    bool isDone = cleared.outcome != FileChangeOutcome::Refused;
    if (isDone || !habits.stopsAtARefusal) {
        isDone = writeWhole(folder, tries, written, text) && isDone;
    }
    if (!habits.writesInPlace && (isDone || !habits.stopsAtARefusal)) {
        isDone = tries.run([&] { return folder.replace(IndexFile::Pending, IndexFile::Current); })
                     .isDone();
    }
    if (isDone) {
        folder.flushRoot();
    } else if (habits.cleansUp) {
        folder.remove(IndexFile::Pending);
    }
    return isDone;
}

StoreActEnd endOf(bool isDone) {
    return {.succeeds = isDone, .code = isDone ? "" : "store.unwritable"};
}

StoreActEnd switchOn(const StoreStage& stage, const WritingHabits& habits) {
    const bool isDone = publish(stage, indexWith(true), habits);
    StoreActEnd end = endOf(isDone || !habits.tellsARefusal);
    end.indexInMemory = indexWith(isDone || habits.forgetsToGoBack);
    return end;
}

std::vector<PlannedCall> publishCalls(ListAfterwards before, ListAfterwards after) {
    std::vector<PlannedCall> calls{
        {.kind = StoreCallKind::Remove, .names = "index.json.new"},
        {.kind = StoreCallKind::Create, .names = "index.json.new"},
        {.kind = StoreCallKind::Write, .names = "index.json.new"},
        {.kind = StoreCallKind::Flush, .names = "index.json.new"},
        {.kind = StoreCallKind::Close, .names = "index.json.new"},
        {.kind = StoreCallKind::Replace, .names = "index.json.new > index.json"},
        {.kind = StoreCallKind::FlushFolder, .names = "."}};
    for (PlannedCall& call : calls) {
        call.afterStop = before;
        call.refused.list = before;
    }
    calls.at(5).afterStop = after;
    calls.at(6).afterStop = after;
    calls.at(6).refused = {.code = "", .succeeds = true, .endsTheAct = false, .list = after};
    return calls;
}

void layWalk(const std::filesystem::path& root) {
    StoreFolderBuilder(root).installed(walk()).file("notes.txt", "mine").build();
}

StoreActPlan switchPlan(const WritingHabits& habits = {}) {
    StoreActPlan plan;
    plan.lay = layWalk;
    plan.act = [habits](const StoreStage& stage) { return switchOn(stage, habits); };
    plan.calls = publishCalls(ListAfterwards::AsBefore, ListAfterwards::AsAfter);
    plan.wish.switchedOn = {walk().fileName()};
    plan.patience = RefusalPatience::TriesAgain;
    return plan;
}

StoreActEnd settle(const StoreStage& stage) {
    const StoreFolderFacade folder(stage.fileSystem, stage.root);
    const StoreLockAttempt lock = folder.tryLock();
    if (lock.lock == nullptr) {
        return endOf(false);
    }
    return endOf(folder.remove(IndexFile::Pending).outcome != FileChangeOutcome::Refused);
}

} // namespace

TEST_CASE("an act of three calls is run once for each way to disturb each call",
          "[addons][store]") {
    StoreActPlan plan;
    plan.lay = [](const std::filesystem::path& root) {
        StoreFolderBuilder(root)
            .switchedOn(walk())
            .file("index.json.new", indexWith(false))
            .build();
    };
    plan.act = [](const StoreStage& stage) -> StoreActEnd {
        const StoreFolderFacade folder(stage.fileSystem, stage.root);
        const RefusalRetryStrategy tries(stage.clock, RefusalPatience::TriesAgain);
        if (folder.look(IndexFile::Pending).presence != FilePresence::File) {
            return {.succeeds = false, .code = "store.index-unreadable"};
        }
        const FileChange replaced =
            tries.run([&] { return folder.replace(IndexFile::Pending, IndexFile::Current); });
        if (replaced.isDone()) {
            folder.flushRoot();
        }
        return endOf(replaced.isDone());
    };
    plan.calls = {
        {.kind = StoreCallKind::Look,
         .names = "index.json.new",
         .refused = {.code = "store.index-unreadable"}},
        {.kind = StoreCallKind::Replace,
         .names = "index.json.new > index.json",
         .afterStop = ListAfterwards::AsAfter},
        {.kind = StoreCallKind::FlushFolder,
         .names = ".",
         .afterStop = ListAfterwards::AsAfter,
         .refused = {
             .code = "", .succeeds = true, .endsTheAct = false, .list = ListAfterwards::AsAfter}}};
    plan.canBeRepeated = false;

    plan.patience = RefusalPatience::TriesAgain;
    const StepReport report = StoreStepIterator::iterate(plan);
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 10);
    CHECK(report.openingRuns == 0);

    plan.canBeRepeated = true;
    CHECK(questionsOf(StoreStepIterator::iterate(plan)) ==
          Questions{StoreQuestion::ActAgainEndsAsPlanned});
}

TEST_CASE("a careful writer raises no question at any step", "[addons][store]") {
    const StepReport report = StoreStepIterator::iterate(switchPlan());
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 25);
}

TEST_CASE("the calls of an act are held to the plan", "[addons][store]") {
    const auto asked = [](const std::function<void(std::vector<PlannedCall>&)>& change) {
        StoreActPlan plan = switchPlan();
        change(plan.calls);
        const StepReport report = StoreStepIterator::iterate(plan);
        CHECK(report.runs == 0);
        return questionsOf(report);
    };
    const Questions expected{StoreQuestion::CallsAreAsPlanned};
    CHECK(asked([](auto& calls) { std::swap(calls.at(3), calls.at(4)); }) == expected);
    CHECK(asked([](auto& calls) { calls.pop_back(); }) == expected);
    CHECK(asked([](auto& calls) { calls.push_back(calls.back()); }) == expected);
    CHECK(asked([](auto& calls) { calls.at(5).names = "index.json.new"; }) == expected);
    CHECK(asked([](auto& calls) { calls.at(5).names = "index.json.new > lock"; }) == expected);
}

TEST_CASE("the plan is held to what lies on the disk after a stop", "[addons][store]") {
    StoreActPlan early = switchPlan();
    early.calls.at(4).afterStop = ListAfterwards::AsAfter;
    const StepReport tooEarly = StoreStepIterator::iterate(early);
    CHECK(questionsOf(tooEarly) == Questions{StoreQuestion::ListIsTheExpectedOne});
    REQUIRE(tooEarly.complaints.size() == 2);
    CHECK(tooEarly.complaints.at(0).step == "stop after call 5, close index.json.new");
    CHECK(tooEarly.complaints.at(1).step ==
          "stop before call 6, replace index.json.new > index.json");
    StoreActPlan late = switchPlan();
    late.calls.at(5).afterStop = ListAfterwards::AsBefore;
    CHECK(questionsOf(StoreStepIterator::iterate(late)) ==
          Questions{StoreQuestion::ListIsTheExpectedOne});
}

TEST_CASE("a writer with a bad habit is found out", "[addons][store]") {
    const auto asked = [](const WritingHabits& habits) {
        return questionsOf(StoreStepIterator::iterate(switchPlan(habits)));
    };
    CHECK(asked({.triesAgain = false}).contains(StoreQuestion::ShortRefusalIsOutlasted));
    CHECK(asked({.stopsAtARefusal = false}).contains(StoreQuestion::RefusalEndsTheAct));
    CHECK(asked({.cleansUp = false}) == Questions{StoreQuestion::NothingIsPending});
    CHECK(asked({.tellsARefusal = false}).contains(StoreQuestion::RefusalIsTold));
    CHECK(asked({.forgetsToGoBack = true}) == Questions{StoreQuestion::MemoryMeetsTheDisk});
}

TEST_CASE("a writer that works on the index itself is found out", "[addons][store]") {
    StoreActPlan plan = switchPlan({.writesInPlace = true});
    plan.calls.erase(plan.calls.begin() + 5);
    for (PlannedCall& call : plan.calls) {
        if (call.names == "index.json.new") {
            call.names = "index.json";
        }
    }
    CHECK(questionsOf(StoreStepIterator::iterate(plan)).contains(StoreQuestion::IndexIsOldOrNew));
}

TEST_CASE("an act that throws is told and does not end the test", "[addons][store]") {
    StoreActPlan plan = switchPlan();
    plan.act = [](const StoreStage& stage) {
        const StoreActEnd end = switchOn(stage, {});
        return end.succeeds ? end : throw std::runtime_error("no room");
    };
    CHECK(questionsOf(StoreStepIterator::iterate(plan)).contains(StoreQuestion::NothingIsThrown));

    plan.act = [](const StoreStage&) -> StoreActEnd { throw std::runtime_error("no room"); };
    const StepReport report = StoreStepIterator::iterate(plan);
    CHECK(report.runs == 0);
    REQUIRE_FALSE(report.complaints.empty());
    std::ostringstream told;
    told << report.complaints.front();
    CHECK(told.str() == "undisturbed: something was thrown: no room");
}

TEST_CASE("an act that is refused though nothing disturbs it is not iterated", "[addons][store]") {
    StoreActPlan plan = switchPlan();
    plan.act = [](const StoreStage& stage) {
        switchOn(stage, {});
        return StoreActEnd{.succeeds = false, .code = "store.full"};
    };
    const StepReport report = StoreStepIterator::iterate(plan);
    CHECK(report.runs == 0);
    CHECK(questionsOf(report) == Questions{StoreQuestion::RefusalIsTold});
}

TEST_CASE("each stopped store is opened with a stop at each step of the opening",
          "[addons][store]") {
    StoreActPlan plan = switchPlan();
    plan.open = settle;
    const StepReport each = StoreStepIterator::iterate(plan);
    CHECK(each.complaints == kNoComplaints);
    CHECK(each.runs == 25);
    CHECK(each.openingRuns == 60);
    plan.openingStops = OpeningStops::BeforeEachCall;
    CHECK(StoreStepIterator::iterate(plan).openingRuns == 30);
    plan.openingStops = OpeningStops::None;
    CHECK(StoreStepIterator::iterate(plan).openingRuns == 0);
}

TEST_CASE("an opening that leaves something, refuses or never rests is found out",
          "[addons][store]") {
    const auto asked = [](const test::StoreAct& open) {
        StoreActPlan plan = switchPlan();
        plan.open = open;
        plan.openingStops = OpeningStops::None;
        return questionsOf(StoreStepIterator::iterate(plan));
    };
    CHECK(asked([](const StoreStage&) { return endOf(true); }) ==
          Questions{StoreQuestion::NothingIsPending});
    CHECK(asked([](const StoreStage& stage) {
              settle(stage);
              return endOf(false);
          }) == Questions{StoreQuestion::OpensAsWriter});
    CHECK(asked([](const StoreStage& stage) -> StoreActEnd {
              settle(stage);
              throw std::runtime_error("no room");
          }) == Questions{StoreQuestion::NothingIsThrown, StoreQuestion::OpensAsWriter});
    CHECK(asked([](const StoreStage& stage) {
              const StoreFolderFacade folder(stage.fileSystem, stage.root);
              settle(stage);
              if (folder.look(IndexFile::Damaged).presence == FilePresence::File) {
                  folder.remove(IndexFile::Damaged);
              } else {
                  folder.create(IndexFile::Damaged);
              }
              return endOf(true);
          }) == Questions{StoreQuestion::NextOpeningChangesNothing});
}

TEST_CASE("a repair that cannot be stopped is found out by the second round only",
          "[addons][store]") {
    StoreActPlan plan = switchPlan();
    plan.open = [](const StoreStage& stage) {
        const StoreFolderFacade folder(stage.fileSystem, stage.root);
        std::vector<u8> bytes;
        {
            const StoreFileOpening index = folder.open(IndexFile::Current);
            if (index.file == nullptr) {
                return endOf(true);
            }
            bytes.resize(index.file->length());
            index.file->readAt(0, bytes);
        }
        folder.remove(IndexFile::Pending);
        folder.remove(IndexFile::Current);
        const StoreFileCreation created = folder.create(IndexFile::Current);
        if (created.file != nullptr) {
            created.file->write(bytes);
            created.file->close();
        }
        return endOf(true);
    };
    plan.openingStops = OpeningStops::None;
    CHECK(StoreStepIterator::iterate(plan).complaints == kNoComplaints);
    plan.openingStops = OpeningStops::BeforeEachCall;
    const StepReport second = StoreStepIterator::iterate(plan);
    CHECK(questionsOf(second).contains(StoreQuestion::ListIsTheExpectedOne));
    REQUIRE_FALSE(second.complaints.empty());
    CHECK(second.complaints.front().step ==
          "stop before call 1, remove index.json.new; then in the opening stop before call 5, "
          "create index.json");
}

TEST_CASE("an act of two publishes may stop with a list of its own between them",
          "[addons][store]") {
    StoreActPlan plan;
    plan.lay = layWalk;
    plan.act = [](const StoreStage& stage) {
        return endOf(publish(stage, indexWith(true)) && publish(stage, emptyIndex()));
    };
    plan.calls = publishCalls(ListAfterwards::AsBefore, ListAfterwards::Halfway);
    plan.calls.at(6).refused.list = ListAfterwards::AsAfter;
    const std::vector<PlannedCall> second =
        publishCalls(ListAfterwards::Halfway, ListAfterwards::AsAfter);
    plan.calls.insert(plan.calls.end(), second.begin(), second.end());
    plan.layHalfway = [](const std::filesystem::path& root) {
        StoreFolderBuilder(root).switchedOn(walk()).build();
    };
    plan.patience = RefusalPatience::TriesAgain;
    const StepReport report = StoreStepIterator::iterate(plan);
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 50);

    plan.layHalfway = nullptr;
    CHECK(questionsOf(StoreStepIterator::iterate(plan)) ==
          Questions{StoreQuestion::ListIsTheExpectedOne});
}

TEST_CASE("an arrival has one name in the plan, and its entry goes before its file",
          "[addons][store]") {
    const auto install = [](bool entryFirst) {
        return [entryFirst](const StoreStage& stage) {
            const StoreFolderFacade folder(stage.fileSystem, stage.root);
            const RefusalRetryStrategy tries(stage.clock, RefusalPatience::FinalAtOnce);
            const ArrivalName arrival = folder.drawArrivalName();
            const PackagePlace place{
                .folder = PackageFolder::Packages,
                .name = StoredNameAdapter::packageNameFrom(walk().fileName()).value()};
            const std::string bytes(walk().bytes.begin(), walk().bytes.end());
            const auto move = [&] {
                return folder.moveToFreeName(arrival, place).outcome != FileChangeOutcome::Refused;
            };
            const auto list = [&] { return publish(stage, indexWith(false)); };
            return endOf(writeWhole(folder, tries, arrival, bytes) &&
                         (entryFirst ? list() && move() : move() && list()));
        };
    };
    const std::string packageName = "packages/" + walk().fileName();
    std::vector<PlannedCall> copy;
    for (const StoreCallKind kind : {StoreCallKind::Create, StoreCallKind::Write,
                                     StoreCallKind::Flush, StoreCallKind::Close}) {
        copy.push_back({.kind = kind, .names = std::string(kDrawnArrival), .tries = 1});
    }
    PlannedCall move{.kind = StoreCallKind::MoveToFreeName,
                     .names = std::string(kDrawnArrival) + " > " + packageName,
                     .afterStop = ListAfterwards::AsAfter,
                     .tries = 1};
    move.refused.list = ListAfterwards::AsAfter;
    const std::vector<PlannedCall> list =
        publishCalls(ListAfterwards::AsBefore, ListAfterwards::AsAfter);

    StoreActPlan plan;
    plan.lay = [](const std::filesystem::path& root) { StoreFolderBuilder(root).build(); };
    plan.patience = RefusalPatience::TriesAgain;
    plan.wish.installed = {walk().fileName()};
    plan.act = install(true);
    plan.calls = copy;
    plan.calls.insert(plan.calls.end(), list.begin(), list.end());
    plan.calls.push_back(move);
    CHECK(StoreStepIterator::iterate(plan).complaints == kNoComplaints);

    move.afterStop = ListAfterwards::AsBefore;
    move.refused.list = ListAfterwards::AsBefore;
    plan.act = install(false);
    plan.calls = copy;
    plan.calls.push_back(move);
    plan.calls.insert(plan.calls.end(), list.begin(), list.end());
    CHECK(questionsOf(StoreStepIterator::iterate(plan)) ==
          Questions{StoreQuestion::EachNewPackageIsNamed});
}
