#include <algorithm>
#include <filesystem>
#include <functional>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/IncomingFolderAdapter.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StagedArrivalAdapter.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageSourceAdapter.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/Paths.h"
#include "engine/platform/SystemRefusal.h"

#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using test::ListAfterwards;
using test::RecordingFileSystemProxy;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreFolderBuilder;

namespace {

using Fault = std::optional<PackageRefusal>;

constexpr SystemRefusal refusalOf(RefusalMeaning meaning) {
    return {.number = std::ranges::find(kRefusalNumbers, meaning, &RefusalNumber::meaning)->number};
}

constexpr SystemRefusal kDenied = refusalOf(RefusalMeaning::Denied);
constexpr SystemRefusal kFull = refusalOf(RefusalMeaning::Full);
constexpr usize kTriesToTheEnd = 41;
constexpr usize kTwoChunks = 70'000;
constexpr std::string_view kSourceName = "source.gwad";

const std::vector<test::StepComplaint> kNoComplaints;

PackageRefusal withNumbers(AddonCode code, u64 first, std::optional<u64> second = std::nullopt) {
    PackageRefusal refusal{.code = code, .values = {RefusalValue::ofInteger(first)}};
    if (second) {
        refusal.values.at(1) = RefusalValue::ofInteger(*second);
    }
    return refusal;
}

std::string noise(usize bytes) {
    std::string text;
    u32 seed = 11;
    for (usize place = 0; place < bytes; ++place) {
        seed = seed * 1'664'525U + 1'013'904'223U;
        text.push_back(static_cast<char>(seed >> 25U));
    }
    return text;
}

PackageId plainIdOf(std::string_view text) {
    const std::vector<u8> bytes(text.begin(), text.end());
    return {.bytes = test::PlainIdentityBuilder(bytes).build().id};
}

class ArrivalStore {
public:
    ArrivalStore()
        : m_scratch("staged-arrival"), m_disk(m_platform, root()), m_folder(m_disk, root()) {
        StoreFolderBuilder(root())
            .installed(SamplePackage::of("lantern"))
            .file("incoming/notes.txt", "mine")
            .build();
    }

    std::filesystem::path root() const { return m_scratch.path() / "store"; }
    std::filesystem::path at(std::string_view name) const { return m_scratch.path() / name; }
    std::filesystem::path source() const { return at(kSourceName); }

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    test::StoreClockProxy& clock() { return m_clock; }

    ArrivalStore& sourceOf(std::string_view text) {
        m_scratch.file(kSourceName, text);
        return *this;
    }

    StagedArrivalAdapter arriving(const std::filesystem::path& root) {
        return {m_disk, root, RefusalRetryStrategy(m_clock, RefusalPatience::TriesAgain)};
    }
    StagedArrivalAdapter arriving() { return arriving(root()); }

    Fault faultOfSource(const std::filesystem::path& path) { return faultBelow(root(), path); }
    Fault faultBelow(const std::filesystem::path& root, const std::filesystem::path& path) {
        const auto opened = arriving(root).openSource(path);
        return opened ? std::nullopt : Fault(opened.error());
    }

    Fault faultOfStaging() {
        StagedArrivalAdapter arrival = arriving();
        const auto opened = arrival.openSource(source());
        REQUIRE(opened.has_value());
        const Fault fault = arrival.stage(*opened);
        CHECK(arrival.staged().has_value() == !fault.has_value());
        CHECK(waiting().size() == (fault ? 0 : 1));
        return fault;
    }

    std::vector<std::filesystem::path> waiting() const {
        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::directory_iterator(root() / "incoming")) {
            if (entry.path().filename() != "notes.txt") {
                files.push_back(entry.path());
            }
        }
        return files;
    }

    test::FolderSnapshot picture() const { return test::FolderSnapshotBuilder::build(root()); }
    usize count(StoreCallKind kind) const {
        return static_cast<usize>(std::ranges::count(m_disk.calls(), kind, &StoreCall::kind));
    }

    StoreFileOpening openStaged(const StagedArrival& staged) const {
        return m_folder.open(staged.name);
    }

private:
    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_folder;
    test::StoreClockProxy m_clock;
};

test::StoreActEnd endOf(const Fault& fault) {
    return {.succeeds = !fault.has_value(),
            .code = fault ? std::string(AddonCodeFlyweight::row(fault->code).spelling) : ""};
}

test::StoreActEnd sweep(const test::StoreStage& stage) {
    IncomingFolderAdapter(StoreFolderFacade(stage.fileSystem, stage.root),
                          RefusalRetryStrategy(stage.clock, RefusalPatience::TriesAgain))
        .sweep();
    return {.succeeds = true, .code = ""};
}

} // namespace

TEST_CASE("an arriving file is copied whole, with the id of its bytes taken on the way",
          "[addons][store]") {
    const usize bytes = GENERATE(as<usize>(), 0, 1, 65'535, 65'536, 65'537, 200'000);
    CAPTURE(bytes);
    const std::string text = noise(bytes);
    ArrivalStore store;
    store.sourceOf(text);
    StagedArrivalAdapter arrival = store.arriving();
    const auto source = arrival.openSource(store.source());
    REQUIRE(source.has_value());
    CHECK(arrival.stage(*source) == std::nullopt);
    REQUIRE(arrival.staged().has_value());
    CHECK(arrival.staged()->fileBytes == bytes);
    CHECK(arrival.staged()->id == plainIdOf(text));
    REQUIRE(store.waiting().size() == 1);
    CHECK(store.waiting().front().filename() == StoredNameAdapter::textOf(arrival.staged()->name));
    CHECK(readTextFile(store.waiting().front()) == text);
    CHECK(readTextFile(store.source()) == text);
    CHECK(store.count(StoreCallKind::Write) == (bytes + 65'535) / 65'536);
    CHECK(store.count(StoreCallKind::Flush) == 1);
    CHECK(store.count(StoreCallKind::Close) == 1);
}

TEST_CASE("the staged copy of a package passes the full intake under its id", "[addons][store]") {
    const SamplePackage package = SamplePackage::of("walk");
    ArrivalStore store;
    store.sourceOf(std::string(package.bytes.begin(), package.bytes.end()));
    StagedArrivalAdapter arrival = store.arriving();
    const auto source = arrival.openSource(store.source());
    REQUIRE(source.has_value());
    REQUIRE(arrival.stage(*source) == std::nullopt);
    const StoreFileOpening copy = store.openStaged(arrival.staged().value());
    REQUIRE(copy.file != nullptr);
    StoredPackageSourceAdapter bytes(*copy.file, RefusalRetryStrategy(store.clock()));
    CHECK(
        game::StoredLabelsBuilder::judgeOf("1.2.0")(bytes, IntakeDepth::Full, arrival.staged()->id)
            .result.accepted.has_value());
}

TEST_CASE("the staged copy goes with its owner unless it was let go", "[addons][store]") {
    ArrivalStore store;
    store.sourceOf("bytes");
    const test::FolderSnapshot before = store.picture();
    {
        StagedArrivalAdapter arrival = store.arriving();
        const auto source = arrival.openSource(store.source());
        REQUIRE(source.has_value());
        CHECK(store.picture() == before);
        CHECK(arrival.stage(*source) == std::nullopt);
        CHECK(arrival.stage(*source) == std::nullopt);
        CHECK(store.waiting().size() == 1);
    }
    CHECK(store.picture() == before);
    CHECK(readTextFile(store.source()) == "bytes");
    {
        StagedArrivalAdapter arrival = store.arriving();
        const auto source = arrival.openSource(store.source());
        REQUIRE(source.has_value());
        CHECK(arrival.stage(*source) == std::nullopt);
        arrival.release();
        CHECK(arrival.staged() == std::nullopt);
    }
    CHECK(store.waiting().size() == 1);
}

TEST_CASE("a source that is no readable plain file is unreadable and nothing is made",
          "[addons][store]") {
    ArrivalStore store;
    store.scratch().folder("folder");
    REQUIRE(store.scratch().linkedFolder("link", store.at("folder")));
    const test::FolderSnapshot before = store.picture();
    CHECK(store.faultOfSource(store.at("absent.gwad")) ==
          withNumbers(AddonCode::FileUnreadable, 2));
#ifdef _WIN32
    CHECK(store.faultOfSource(store.at("nowhere/absent.gwad")) ==
          withNumbers(AddonCode::FileUnreadable, 3));
#else
    CHECK(store.faultOfSource(store.at("nowhere/absent.gwad")) ==
          withNumbers(AddonCode::FileUnreadable, 2));
#endif
    CHECK(store.faultOfSource(store.at("folder")) == withNumbers(AddonCode::FileUnreadable, 0));
    CHECK(store.faultOfSource(store.at("link")) == withNumbers(AddonCode::FileUnreadable, 0));
    CHECK(store.count(StoreCallKind::Open) == 0);
    CHECK(store.clock().pauses().empty());
    CHECK(store.picture() == before);
}

TEST_CASE("a source that is not on this device is told so and never opened", "[addons][store]") {
    ArrivalStore store;
    store.sourceOf("bytes");
    store.disk().answerLook(
        store.source(), {.presence = FilePresence::NotLocal, .length = 5, .refusal = std::nullopt});
    CHECK(store.faultOfSource(store.source()) ==
          PackageRefusal{.code = AddonCode::PackageNotLocal});
    CHECK(store.count(StoreCallKind::Open) == 0);
}

TEST_CASE("a source that another program holds is waited for and is then unreadable",
          "[addons][store]") {
    ArrivalStore store;
    store.sourceOf("bytes");
    store.disk().refuse({.kind = StoreCallKind::Open}, kDenied, kTriesToTheEnd - 1);
    CHECK(store.faultOfSource(store.source()) == std::nullopt);
    store.disk().refuse({.kind = StoreCallKind::Open}, kDenied, kTriesToTheEnd);
    CHECK(store.faultOfSource(store.source()) ==
          withNumbers(AddonCode::FileUnreadable, kDenied.number));
}

TEST_CASE("a source of 256 MiB is taken and one of a byte more is too large", "[addons][store]") {
    constexpr u64 kMostBytes = 268'435'456;
    ArrivalStore store;
    store.sourceOf("");
    std::filesystem::resize_file(store.source(), kMostBytes);
    CHECK(store.faultOfSource(store.source()) == std::nullopt);
    std::filesystem::resize_file(store.source(), kMostBytes + 1);
    CHECK(store.faultOfSource(store.source()) ==
          withNumbers(AddonCode::FileTooLarge, kMostBytes + 1, kMostBytes));
}

TEST_CASE("a file in the store is no source, whichever path leads to it", "[addons][store]") {
    const PackageRefusal inside{.code = AddonCode::StoreSourceInside};
    ArrivalStore store;
    store.scratch()
        .file("store/received/lantern-0123456789abcdef.gwad", "bytes")
        .file("store/deeper/below/other.gwad", "bytes")
        .file("store2/other.gwad", "bytes");
    REQUIRE(store.scratch().linkedFolder("way-in", store.root() / "received"));
    REQUIRE(store.scratch().linkedFolder("second-root", store.root()));
    REQUIRE(store.scratch().linkedFolder("store/way-out", store.at("store2")));
    const test::FolderSnapshot before = store.picture();

    CHECK(store.faultOfSource(store.root() / "index.json") == inside);
    CHECK(store.faultOfSource(store.root() / "received/lantern-0123456789abcdef.gwad") == inside);
    CHECK(store.faultOfSource(store.root() / "deeper/below/other.gwad") == inside);
    CHECK(store.faultOfSource(store.at("way-in/lantern-0123456789abcdef.gwad")) == inside);
    CHECK(store.faultOfSource(store.at("second-root/index.json")) == inside);
    CHECK(store.faultBelow(store.at("second-root"), store.root() / "index.json") == inside);

    CHECK(store.faultOfSource(store.at("store2/other.gwad")) == std::nullopt);
    CHECK(store.faultOfSource(store.root() / "way-out/other.gwad") == std::nullopt);
    CHECK(store.picture() == before);
}

TEST_CASE("a source is refused when nobody can tell whether it lies in the store",
          "[addons][store]") {
    ArrivalStore store;
    store.sourceOf("bytes").scratch().file("plain", "no folder");
    CHECK(store.faultBelow(store.at("plain"), store.source()) ==
          PackageRefusal{.code = AddonCode::StoreSourceInside});
}

TEST_CASE("a source is opened before there is any store, and none is made", "[addons][store]") {
    ArrivalStore store;
    store.sourceOf("bytes");
    CHECK(store.faultBelow(store.at("not-yet"), store.source()) == std::nullopt);
    CHECK(store.faultBelow(store.at("not/yet"), store.source()) == std::nullopt);
    CHECK_FALSE(std::filesystem::exists(store.at("not-yet")));
    CHECK_FALSE(std::filesystem::exists(store.at("not")));
}

TEST_CASE("a source that gets another length while it is copied is a changed file",
          "[addons][store]") {
    const usize laterBytes = GENERATE(kTwoChunks - 1, kTwoChunks + 1);
    CAPTURE(laterBytes);
    ArrivalStore store;
    store.sourceOf(noise(kTwoChunks));
    store.disk().refuseWhile({.kind = StoreCallKind::Read, .nth = 2}, kFull, [&] {
        std::filesystem::rename(store.source(), store.at("moved.gwad"));
        store.sourceOf(noise(laterBytes));
        return false;
    });
    CHECK(store.faultOfStaging() == withNumbers(AddonCode::FileChanged, kTwoChunks, laterBytes));
    CHECK(store.count(StoreCallKind::Flush) == 0);
}

#ifndef _WIN32
TEST_CASE("a source that grows or shrinks under its reader is a changed file", "[addons][store]") {
    const usize laterBytes = GENERATE(usize{65'540}, usize{12}, kTwoChunks + 3);
    CAPTURE(laterBytes);
    ArrivalStore store;
    store.sourceOf(noise(kTwoChunks));
    store.disk().refuseWhile({.kind = StoreCallKind::Read, .nth = 2}, kFull, [&] {
        std::filesystem::resize_file(store.source(), laterBytes);
        return false;
    });
    CHECK(store.faultOfStaging() ==
          withNumbers(AddonCode::FileChanged, kTwoChunks, std::max(laterBytes, usize{65'536})));
}
#endif

TEST_CASE("a source that is deleted while it is copied is copied to its end", "[addons][store]") {
    ArrivalStore store;
    store.sourceOf(noise(kTwoChunks));
    store.disk().refuseWhile({.kind = StoreCallKind::Read, .nth = 2}, kFull, [&] {
        std::filesystem::remove(store.source());
        return false;
    });
    CHECK(store.faultOfStaging() == std::nullopt);
}

TEST_CASE("each refused step of the copy ends it with its code and leaves no file",
          "[addons][store]") {
    struct RefusedStep {
        StoreCallKind kind = StoreCallKind::Create;
        AddonCode code = AddonCode::StoreUnwritable;
    };
    const auto [kind, code] = GENERATE(
        RefusedStep{.kind = StoreCallKind::Create}, RefusedStep{.kind = StoreCallKind::Write},
        RefusedStep{.kind = StoreCallKind::Flush}, RefusedStep{.kind = StoreCallKind::Close},
        RefusedStep{.kind = StoreCallKind::Read, .code = AddonCode::FileUnreadable});
    CAPTURE(kind);
    ArrivalStore store;
    store.sourceOf(noise(kTwoChunks));
    const test::FolderSnapshot before = store.picture();
    store.disk().refuse({.kind = kind}, kFull);
    CHECK(store.faultOfStaging() == withNumbers(code, kFull.number));
    CHECK(store.picture() == before);
    CHECK(store.count(StoreCallKind::Remove) == (kind == StoreCallKind::Create ? 0 : 1));
    CHECK(store.faultOfStaging() == std::nullopt);
}

TEST_CASE("after a refused write nothing more is read or flushed", "[addons][store]") {
    ArrivalStore store;
    store.sourceOf(noise(kTwoChunks));
    store.disk().refuse({.kind = StoreCallKind::Write}, kFull);
    CHECK(store.faultOfStaging() == withNumbers(AddonCode::StoreUnwritable, kFull.number));
    CHECK(store.count(StoreCallKind::Read) == 1);
    CHECK(store.count(StoreCallKind::Flush) == 0);
}

TEST_CASE("a copy that another program holds is waited for before it is left to the sweep",
          "[addons][store]") {
    const usize refusals = GENERATE(kTriesToTheEnd - 1, kTriesToTheEnd);
    CAPTURE(refusals);
    ArrivalStore store;
    store.sourceOf("bytes");
    {
        StagedArrivalAdapter arrival = store.arriving();
        const auto source = arrival.openSource(store.source());
        REQUIRE(source.has_value());
        REQUIRE(arrival.stage(*source) == std::nullopt);
        store.disk().refuse({.kind = StoreCallKind::Remove}, kDenied, refusals);
    }
    CHECK(store.waiting().size() == (refusals == kTriesToTheEnd ? 1 : 0));
}

TEST_CASE("a store in which every drawn name is taken cannot be written", "[addons][store]") {
#ifdef _WIN32
    constexpr SystemRefusal kExists{.number = 183};
#else
    constexpr SystemRefusal kExists{.number = EEXIST};
#endif
    ArrivalStore store;
    store.sourceOf("bytes");
    for (usize draw = 1; draw <= 5; ++draw) {
        store.disk().refuse({.kind = StoreCallKind::Create, .nth = draw}, kExists);
    }
    CHECK(store.faultOfStaging() == PackageRefusal{.code = AddonCode::StoreUnwritable});
    CHECK(store.count(StoreCallKind::Remove) == 0);
}

TEST_CASE("a copy that is broken off by an exception leaves no file", "[addons][store]") {
    ArrivalStore store;
    store.sourceOf(noise(kTwoChunks));
    const test::FolderSnapshot before = store.picture();
    store.disk().refuseWhile({.kind = StoreCallKind::Read, .nth = 2}, kFull,
                             []() -> bool { throw std::bad_alloc(); });
    const auto stageOnce = [&] {
        StagedArrivalAdapter arrival = store.arriving();
        const auto source = arrival.openSource(store.source());
        return arrival.stage(source.value());
    };
    CHECK_THROWS_AS(stageOnce(), std::bad_alloc);
    CHECK(store.picture() == before);
}

TEST_CASE("a stop at any step of the copy leaves one waiting file at most, which the sweep takes",
          "[addons][store]") {
    test::HostileFolderBuilder outside("staged-arrival-source");
    outside.file(kSourceName, noise(kTwoChunks));
    const std::filesystem::path path = outside.path() / kSourceName;
    const std::string source = paths::genericUtf8(path);
    const std::string arrival(test::kDrawnArrival);
    const test::PlannedRefusalEnd unreadable{.code = "file.unreadable"};
    const test::PlannedRefusalEnd harmless{
        .code = "", .succeeds = true, .endsTheAct = false, .list = ListAfterwards::AsAfter};

    test::StoreActPlan plan;
    plan.lay = [](const std::filesystem::path& root) {
        StoreFolderBuilder(root)
            .switchedOn(SamplePackage::of("lantern"))
            .file("incoming/notes.txt", "mine")
            .build();
    };
    plan.act = [&](const test::StoreStage& stage) {
        StagedArrivalAdapter arriving(
            stage.fileSystem, stage.root,
            RefusalRetryStrategy(stage.clock, RefusalPatience::TriesAgain));
        const auto opened = arriving.openSource(path);
        return endOf(opened ? arriving.stage(*opened) : Fault(opened.error()));
    };
    plan.open = sweep;
    plan.patience = RefusalPatience::TriesAgain;
    plan.calls = {{.kind = StoreCallKind::Look, .names = source, .refused = unreadable},
                  {.kind = StoreCallKind::Open, .names = source, .refused = unreadable},
                  {.kind = StoreCallKind::Look, .names = ".", .refused = harmless},
                  {.kind = StoreCallKind::Create, .names = arrival},
                  {.kind = StoreCallKind::Read,
                   .names = source,
                   .refused = unreadable,
                   .tries = kTriesToTheEnd},
                  {.kind = StoreCallKind::Write, .names = arrival},
                  {.kind = StoreCallKind::Read,
                   .names = source,
                   .refused = unreadable,
                   .tries = kTriesToTheEnd},
                  {.kind = StoreCallKind::Write, .names = arrival},
                  {.kind = StoreCallKind::Open, .names = source, .refused = harmless, .tries = 1},
                  {.kind = StoreCallKind::Flush, .names = arrival},
                  {.kind = StoreCallKind::Close, .names = arrival},
                  {.kind = StoreCallKind::Remove, .names = arrival, .refused = harmless}};
    const test::StepReport report = test::StoreStepIterator::iterate(plan);
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs == 43);
}
