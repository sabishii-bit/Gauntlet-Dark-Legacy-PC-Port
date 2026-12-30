#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/PackageExportCommand.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/core/Expected.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/StoreProbeFacade.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using test::FolderSnapshot;
using test::FolderSnapshotBuilder;
using test::RecordingFileSystemProxy;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreFolderBuilder;

namespace {

using Answer = Expected<ExportedPackage, PackageExportRefusal>;

constexpr SystemRefusal refusalOf(RefusalMeaning meaning) {
    return {.number = std::ranges::find(kRefusalNumbers, meaning, &RefusalNumber::meaning)->number};
}

constexpr VersionNumbers kGame{1, 2, 0};
constexpr SystemRefusal kDenied = refusalOf(RefusalMeaning::Denied);
constexpr SystemRefusal kFull = refusalOf(RefusalMeaning::Full);
constexpr usize kTriesToTheEnd = 41;
constexpr usize kEndless = 1'000;
constexpr usize kChunk = 65'536;
constexpr usize kTwoChunks = 70'000;

SamplePackage packageOf(usize bytes) {
    SamplePackage package{.addon = "noise", .version = 0, .bytes = {}, .id = {}};
    u32 seed = 11;
    while (package.bytes.size() < bytes) {
        seed = seed * 1'664'525U + 1'013'904'223U;
        package.bytes.push_back(static_cast<u8>(seed >> 24U));
    }
    package.id =
        test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(package.bytes).build().id);
    return package;
}

std::string textOf(const SamplePackage& package) {
    return {package.bytes.begin(), package.bytes.end()};
}

PackageExportRefusal ofTheStore(AddonCode code,
                                const std::optional<SystemRefusal>& refusal = std::nullopt) {
    PackageExportRefusal expected{.reason = {.code = code}};
    if (refusal) {
        expected.reason.values.front() = RefusalValue::ofInteger(refusal->number);
    }
    return expected;
}

PackageExportRefusal ofTheTarget(AddonCode code,
                                 const std::optional<SystemRefusal>& refusal = std::nullopt) {
    PackageExportRefusal expected = ofTheStore(code, refusal);
    expected.isAboutTheTarget = true;
    return expected;
}

PackageExportRefusal unknown(std::string_view word) {
    PackageExportRefusal expected = ofTheStore(AddonCode::StoreUnknownPackage);
    expected.reason.values.front() = RefusalValue::ofText(word);
    return expected;
}

class ExportStore {
public:
    explicit ExportStore(SamplePackage package = packageOf(kTwoChunks))
        : m_package(std::move(package)), m_scratch("package-export"),
          m_home(StorePathRuleChain::wholeRoot(m_scratch.path() / "home")),
          m_disk(m_platform, root()) {
        m_scratch.folder("home/.gdl-launcher").folder("out");
        m_clock.setDay(test::kSampleDay);
    }

    static ExportStore& laid(ExportStore& store) {
        StoreFolderBuilder(store.root()).switchedOn(store.m_package).build();
        return store;
    }

    std::filesystem::path root() const { return m_home / "addons"; }
    std::filesystem::path at(std::string_view name) const {
        return m_home.parent_path() / std::filesystem::path(name);
    }
    std::filesystem::path target() const { return at("out/noise.gwad"); }
    std::filesystem::path part() const { return at("out/noise.gwad.part"); }
    std::filesystem::path storedName() const {
        return std::filesystem::path("packages") / m_package.fileName();
    }
    std::filesystem::path stored() const { return root() / storedName(); }

    const SamplePackage& package() const { return m_package; }
    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    test::StoreClockProxy& clock() { return m_clock; }

    ExportStore& leftover(std::string_view text) {
        m_scratch.file("out/noise.gwad.part", text);
        return *this;
    }

    Answer exportWith(RecordingFileSystemProxy& disk, const PackageExportRequest& request) {
        return PackageExportCommand(disk, m_clock, m_home, kGame, RefusalPatience::TriesAgain)
            .execute(request);
    }
    Answer exportTo(const std::filesystem::path& target) {
        return exportWith(m_disk, {.package = m_package.id, .target = target});
    }

    PackageExportRefusal refusal(const PackageExportRequest& request) {
        const FolderSnapshot home = FolderSnapshotBuilder::build(m_home);
        const Answer answer = exportWith(m_disk, request);
        CHECK(FolderSnapshotBuilder::build(m_home) == home);
        REQUIRE_FALSE(answer.has_value());
        return answer.error();
    }
    PackageExportRefusal refusalAt(const std::filesystem::path& target) {
        return refusal({.package = m_package.id, .target = target});
    }
    PackageExportRefusal refusal() { return refusalAt(target()); }

    FolderSnapshot outside() const { return FolderSnapshotBuilder::build(at("out")); }
    usize count(StoreCallKind kind) const {
        return static_cast<usize>(std::ranges::count(m_disk.calls(), kind, &StoreCall::kind));
    }

private:
    SamplePackage m_package;
    test::HostileFolderBuilder m_scratch;
    std::filesystem::path m_home;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    test::StoreClockProxy m_clock;
};

void checkWritten(const ExportStore& store) {
    CHECK(readTextFile(store.target()) == textOf(store.package()));
    CHECK(store.outside().entries.size() == 1);
}

#ifdef _WIN32
std::filesystem::path folderOfAnAbsentDrive() {
    std::error_code absent;
    for (char letter = 'Z'; letter > 'C'; --letter) {
        const std::filesystem::path drive(std::string(1, letter) + ":/");
        if (!std::filesystem::exists(drive, absent)) {
            return drive;
        }
    }
    SKIP("every drive letter is taken");
}
#endif

std::vector<std::filesystem::path> targetsOutOfReach(const ExportStore& store) {
    return {
        store.at("out/lost/noise.gwad"),        store.at("out/lost/deeper/noise.gwad"),
        store.at("out/way-in/noise.gwad"),
#ifdef _WIN32
        folderOfAnAbsentDrive() / "noise.gwad", folderOfAnAbsentDrive() / "deeper/noise.gwad",
#endif
    };
}

class CurrentFolder {
public:
    explicit CurrentFolder(const std::filesystem::path& folder)
        : m_before(std::filesystem::current_path()) {
        std::filesystem::current_path(folder);
    }
    ~CurrentFolder() {
        std::error_code ignored;
        std::filesystem::current_path(m_before, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(CurrentFolder);

private:
    std::filesystem::path m_before;
};

} // namespace

TEST_CASE("an export writes the stored bytes and leaves the store as it was", "[addons][store]") {
    const usize bytes = GENERATE(as<usize>(), 1, 65'535, 65'536, 65'537, 200'000);
    const bool isReceived = GENERATE(false, true);
    CAPTURE(bytes, isReceived);
    ExportStore store(packageOf(bytes));
    StoreFolderBuilder folder(store.root());
    (isReceived ? folder.received(store.package()) : folder.switchedOn(store.package())).build();
    const FolderSnapshot home = FolderSnapshotBuilder::build(store.root().parent_path());
    store.disk().flushForReal();

    const Answer answer = store.exportTo(store.target());
    REQUIRE(answer.has_value());
    CHECK(*answer ==
          ExportedPackage{.id = PackageIdTextAdapter::fromText(store.package().id).value(),
                          .fileBytes = bytes});
    checkWritten(store);
    CHECK(FolderSnapshotBuilder::build(store.root().parent_path()) == home);
    CHECK(store.count(StoreCallKind::TakeLock) == 0);
    CHECK(store.count(StoreCallKind::MakeFolder) == 0);
    CHECK(store.count(StoreCallKind::Remove) == 0);
    CHECK(store.count(StoreCallKind::Replace) == 0);
    CHECK(store.count(StoreCallKind::Flush) == 1);
    CHECK(store.count(StoreCallKind::FlushFolder) == 1);
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("an add-on is exported while a game holds the store", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store);
    const test::StoreProbeFacade game(store.root() / "lock");
    REQUIRE(game.holds());
    CHECK(store.exportTo(store.target()).has_value());
    checkWritten(store);
    CHECK(store.clock().pauses().empty());
}

TEST_CASE("a target without a folder in its name is written to the current folder",
          "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store);
    const CurrentFolder current(store.at("out"));
    CHECK(store.exportTo("noise.gwad").has_value());
    checkWritten(store);
}

TEST_CASE("an export reads the store that the line names", "[addons][store]") {
    ExportStore store;
    const std::filesystem::path named = store.at("elsewhere");
    StoreFolderBuilder(named).installed(store.package()).build();
    CHECK(store.refusal() == unknown(store.package().id));

    const PackageExportRequest request{
        .package = store.package().id, .target = store.target(), .store = named};
    CHECK(store.exportWith(store.disk(), request).has_value());
    checkWritten(store);
    CHECK(store.refusal({.package = store.package().id,
                         .target = named / "packages/copy.gwad",
                         .store = named}) == ofTheTarget(AddonCode::StoreTargetInside));
}

TEST_CASE("whatever stands at the target stays and refuses the export", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store);
    store.scratch().file("out/file.gwad", "mine").folder("out/folder.gwad").file("away/a.txt", "a");
    REQUIRE(store.scratch().linkedFolder("out/link.gwad", store.at("away")));
    const FolderSnapshot before = store.outside();
    for (const std::string_view name : {"file.gwad", "folder.gwad", "link.gwad"}) {
        CAPTURE(name);
        CHECK(store.refusalAt(store.at("out") / name) == ofTheTarget(AddonCode::StoreTargetExists));
    }
    store.disk().answerLook(
        store.target(), {.presence = FilePresence::NotLocal, .length = 4, .refusal = std::nullopt});
    CHECK(store.refusal() == ofTheTarget(AddonCode::StoreTargetExists));
    CHECK(store.outside() == before);
    CHECK(store.count(StoreCallKind::Create) == 0);
    CHECK(store.count(StoreCallKind::Remove) == 0);
}

TEST_CASE("a target that appears during the copy keeps its bytes and the part file goes",
          "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store).disk().refuseWhile({.kind = StoreCallKind::MoveToFreeName}, kFull,
                                                [&] {
                                                    store.scratch().file("out/noise.gwad", "mine");
                                                    return false;
                                                });
    CHECK(store.refusal() == ofTheTarget(AddonCode::StoreTargetExists));
    CHECK(readTextFile(store.target()) == "mine");
    CHECK(store.outside().entries.size() == 1);
}

TEST_CASE("no path into the store or the launcher's state is a target", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store);
    store.scratch().folder("home/.gdl-launcher/journal");
    REQUIRE(store.scratch().linkedFolder("way-in", store.root() / "packages"));
    REQUIRE(store.scratch().linkedFolder("way-in-state", store.at("home/.gdl-launcher")));
    REQUIRE(store.scratch().linkedFolder("home/addons/way-out", store.at("out")));
    for (const std::string_view name :
         {"home/addons/new.gwad", "home/addons/index.json", "home/addons/packages/new.gwad",
          "home/addons/new/new.gwad", "home/addons", "home/addons/way-out", "way-in/new.gwad",
          "out/../way-in/new.gwad", "home/.gdl-launcher/new.gwad",
          "home/.gdl-launcher/journal/new.gwad", "way-in-state/new.gwad"}) {
        CAPTURE(name);
        CHECK(store.refusalAt(store.at(name)) == ofTheTarget(AddonCode::StoreTargetInside));
    }
    CHECK(store.count(StoreCallKind::Create) == 0);
    CHECK(store.exportTo(store.at("home/beside.gwad")).has_value());
    CHECK(store.exportTo(store.at("home/addons/way-out/noise.gwad")).has_value());
    checkWritten(store);
}

TEST_CASE("a target is refused when nobody can tell whether the launcher's state holds it",
          "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store);
    std::filesystem::remove(store.at("home/.gdl-launcher"));
    store.disk().answerLook(store.at("home/.gdl-launcher"),
                            {.presence = FilePresence::Unreadable, .refusal = kDenied});
    CHECK(store.refusal() == ofTheTarget(AddonCode::StoreTargetInside));
}

TEST_CASE("a target that cannot be reached is one that cannot be written to", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store);
    REQUIRE(store.scratch().linkedFolder("out/lost", store.at("nowhere")));
    REQUIRE(store.scratch().linkedFolder("out/way-in", store.root() / "nowhere"));
    const FolderSnapshot before = store.outside();
    const std::vector<std::filesystem::path> targets = targetsOutOfReach(store);
    for (const std::filesystem::path& target : targets) {
        CAPTURE(target);
        const PackageExportRefusal refusal = store.refusalAt(target);
        CHECK(refusal.reason.code == AddonCode::PackOutput);
        CHECK(refusal.isAboutTheTarget);
        const SystemRefusal number{.number =
                                       static_cast<u32>(refusal.reason.values.front().integer)};
        CHECK(number.meaning() == RefusalMeaning::Gone);
    }
    CHECK(store.outside() == before);
    CHECK(store.count(StoreCallKind::Create) == 0);
}

TEST_CASE("a link that leads nowhere is something that stands at the target", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store);
    REQUIRE(store.scratch().linkedFolder("out/noise.gwad", store.at("nowhere")));
    CHECK(store.refusal() == ofTheTarget(AddonCode::StoreTargetExists));
    CHECK(store.count(StoreCallKind::Create) == 0);
}

#ifndef _WIN32
TEST_CASE("a target in a folder that is closed to this user cannot be written to",
          "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store).scratch().folder("closed/inner");
    const std::filesystem::path closed = store.at("closed");
    std::filesystem::permissions(closed, std::filesystem::perms::none);
    std::error_code refused;
    const bool isOpenToThisUser = std::filesystem::exists(closed / "inner", refused);
    const PackageExportRefusal refusal = store.refusalAt(closed / "inner/noise.gwad");
    std::filesystem::permissions(closed, std::filesystem::perms::owner_all);
    if (isOpenToThisUser) {
        SKIP("this user looks into folders without permission");
    }
    CHECK(refusal == ofTheTarget(AddonCode::PackOutput, SystemRefusal{.number = EACCES}));
}
#endif

TEST_CASE("the part file of a stopped export is replaced", "[addons][store]") {
    const SamplePackage package = packageOf(kTwoChunks);
    const std::string whole = textOf(package);
    const usize left = GENERATE(as<usize>(), 0, 1, 10, kChunk - 1, kChunk, kTwoChunks);
    CAPTURE(left);
    ExportStore store(package);
    ExportStore::laid(store).leftover(whole.substr(0, left));
    CHECK(store.exportTo(store.target()).has_value());
    checkWritten(store);
    CHECK(store.count(StoreCallKind::Remove) == 1);
}

TEST_CASE("a part file is compared with the package over 65,536 bytes and no further",
          "[addons][store]") {
    const SamplePackage package = packageOf(kTwoChunks);
    const usize place = GENERATE(kChunk - 1, kChunk);
    CAPTURE(place);
    std::string other = textOf(package);
    other.at(place) = static_cast<char>(other.at(place) ^ 1);
    ExportStore store(package);
    ExportStore::laid(store).leftover(other);
    const Answer answer = store.exportTo(store.target());
    if (place == kChunk) {
        CHECK(answer.has_value());
        checkWritten(store);
        return;
    }
    REQUIRE_FALSE(answer.has_value());
    CHECK(answer.error() == ofTheTarget(AddonCode::StoreTargetExists));
    CHECK(readTextFile(store.part()) == other);
}

TEST_CASE("a file at the part's name that no export left there keeps its bytes",
          "[addons][store]") {
    const SamplePackage package = packageOf(100);
    const std::string whole = textOf(package);
    std::string other = whole;
    other.back() = static_cast<char>(other.back() ^ 1);
    const std::array<std::string, 4> foreign{"mine", other, whole + "more", whole.substr(1)};
    for (const std::string& text : foreign) {
        ExportStore store(package);
        ExportStore::laid(store).leftover(text);
        CHECK(store.refusal() == ofTheTarget(AddonCode::StoreTargetExists));
        CHECK(readTextFile(store.part()) == text);
        CHECK(store.outside().entries.size() == 1);
        CHECK(store.count(StoreCallKind::Remove) == 0);
    }
}

TEST_CASE("what is no plain file on this device at the part's name stays and is never opened",
          "[addons][store]") {
    const std::array<std::function<void(ExportStore&)>, 3> strangers{
        [](ExportStore& store) { store.scratch().folder("out/noise.gwad.part"); },
        [](ExportStore& store) {
            store.scratch().file("away/a.txt", "a");
            REQUIRE(store.scratch().linkedFolder("out/noise.gwad.part", store.at("away")));
        },
        [](ExportStore& store) {
            store.leftover("").disk().answerLook(
                store.part(),
                {.presence = FilePresence::NotLocal, .length = 0, .refusal = std::nullopt});
        }};
    for (const auto& stranger : strangers) {
        ExportStore store;
        stranger(ExportStore::laid(store));
        const FolderSnapshot before = store.outside();
        CHECK(store.refusal() == ofTheTarget(AddonCode::StoreTargetExists));
        CHECK(store.outside() == before);
        CHECK(std::ranges::none_of(store.disk().calls(), [&](const StoreCall& call) {
            return call.name == store.part() && call.kind != StoreCallKind::Look;
        }));
    }
}

TEST_CASE("a part file that another program makes first stays", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store).disk().refuseWhile({.kind = StoreCallKind::Create}, kFull, [&] {
        store.leftover("mine");
        return false;
    });
    CHECK(store.refusal() == ofTheTarget(AddonCode::StoreTargetExists));
    CHECK(readTextFile(store.part()) == "mine");
    CHECK(store.outside().entries.size() == 1);
}

TEST_CASE("a second export to one target leaves the part file of the first alone",
          "[addons][store]") {
    const test::ChosenCall moment =
        GENERATE(test::ChosenCall{.kind = StoreCallKind::Write, .name = {}, .nth = 1},
                 test::ChosenCall{.kind = StoreCallKind::Write, .name = {}, .nth = 2},
                 test::ChosenCall{.kind = StoreCallKind::Flush, .name = {}, .nth = 1});
    CAPTURE(moment.kind, moment.nth);
    ExportStore store(packageOf(200'000));
    ExportStore::laid(store);
    PlatformStoreFileSystemAdapter platform;
    RecordingFileSystemProxy other(platform, store.root());
    std::optional<Answer> second;
    store.disk().refuseWhile(moment, kFull, [&] {
        second = store.exportWith(other, {.package = store.package().id, .target = store.target()});
        return false;
    });
    CHECK(store.exportTo(store.target()).has_value());
    REQUIRE(second.has_value());
    REQUIRE_FALSE(second->has_value());
    CHECK(second->error() == ofTheTarget(AddonCode::StoreTargetExists));
    CHECK(std::ranges::none_of(other.calls(), [](const StoreCall& call) {
        return call.kind == StoreCallKind::Remove || call.kind == StoreCallKind::Create;
    }));
    checkWritten(store);
}

TEST_CASE("a file that took the name of the part file is neither published nor deleted",
          "[addons][store]") {
    const SystemRefusal refusal = GENERATE(kDenied, kFull);
    const bool isReplaced = GENERATE(false, true);
    CAPTURE(refusal.number, isReplaced);
    ExportStore store;
    ExportStore::laid(store).disk().refuseWhile({.kind = StoreCallKind::MoveToFreeName}, refusal,
                                                [&] {
                                                    std::filesystem::remove(store.part());
                                                    if (isReplaced) {
                                                        store.leftover("other");
                                                    }
                                                    return true;
                                                });
    CHECK(store.refusal() ==
          ofTheTarget(AddonCode::PackOutput, refusal == kDenied ? SystemRefusal{} : refusal));
    CHECK(store.count(StoreCallKind::MoveToFreeName) == 1);
    CHECK(store.count(StoreCallKind::Remove) == 0);
    CHECK_FALSE(std::filesystem::exists(store.target()));
    REQUIRE(std::filesystem::exists(store.part()) == isReplaced);
    if (isReplaced) {
        CHECK(readTextFile(store.part()) == "other");
    }
}

TEST_CASE("a stored package that changed is corrupt and nothing of it is left at the target",
          "[addons][store]") {
    const SamplePackage sound = packageOf(kTwoChunks);
    for (const usize place : {usize{0}, kChunk, kTwoChunks - 1}) {
        CAPTURE(place);
        SamplePackage changed = sound;
        changed.bytes.at(place) ^= 1U;
        ExportStore store(sound);
        StoreFolderBuilder(store.root())
            .entry(SampleEntry(sound))
            .package("packages", changed)
            .build();
        CHECK(store.refusal() == ofTheStore(AddonCode::PackageCorrupt));
        CHECK(store.count(StoreCallKind::Create) == 1);
        CHECK(store.count(StoreCallKind::MoveToFreeName) == 0);
        CHECK(store.outside().entries.empty());
    }
}

TEST_CASE("a stored package that is refused before its bytes are read makes no part file",
          "[addons][store]") {
    using Fault = std::pair<std::function<void(ExportStore&)>, PackageExportRefusal>;
    const std::array<Fault, 4> faults{
        Fault{[](const ExportStore& store) {
                  std::filesystem::resize_file(store.stored(), kTwoChunks + 1);
              },
              ofTheStore(AddonCode::PackageCorrupt)},
        Fault{[](const ExportStore& store) { std::filesystem::remove(store.stored()); },
              ofTheStore(AddonCode::PackageMissing)},
        Fault{[](const ExportStore& store) {
                  std::filesystem::remove(store.stored());
                  std::filesystem::create_directory(store.stored());
              },
              ofTheStore(AddonCode::PackageNotRegular)},
        Fault{[](ExportStore& store) {
                  store.disk().refuse({.kind = StoreCallKind::Open, .name = store.storedName()},
                                      kDenied, kTriesToTheEnd);
              },
              ofTheStore(AddonCode::PackageUnreadable, kDenied)}};
    for (const auto& [spoil, expected] : faults) {
        ExportStore store;
        spoil(ExportStore::laid(store));
        CHECK(store.refusal() == expected);
        CHECK(store.count(StoreCallKind::Create) == 0);
        CHECK(store.outside().entries.empty());
    }
}

TEST_CASE("an add-on that is removed while its export begins is missing", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store).disk().refuseWhile({.kind = StoreCallKind::Open, .nth = 2}, kFull,
                                                [&] {
                                                    std::filesystem::remove(store.stored());
                                                    return false;
                                                });
    const Answer answer = store.exportTo(store.target());
    REQUIRE_FALSE(answer.has_value());
    CHECK(answer.error() == ofTheStore(AddonCode::PackageMissing));
    CHECK(store.outside().entries.empty());
}

#ifndef _WIN32
TEST_CASE("a stored package that is cut while it is copied is changed", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store).disk().refuseWhile({.kind = StoreCallKind::Write}, kFull, [&] {
        std::filesystem::resize_file(store.stored(), kChunk + 3);
        return false;
    });
    const Answer answer = store.exportTo(store.target());
    REQUIRE_FALSE(answer.has_value());
    CHECK(answer.error() == ofTheStore(AddonCode::PackageChanged));
    CHECK(store.outside().entries.empty());
}
#endif

TEST_CASE("a step that the target refuses ends the export with the system's number and no file",
          "[addons][store]") {
    const StoreCallKind kind =
        GENERATE(StoreCallKind::Create, StoreCallKind::Write, StoreCallKind::Flush,
                 StoreCallKind::Close, StoreCallKind::MoveToFreeName);
    CAPTURE(kind);
    ExportStore store;
    ExportStore::laid(store).disk().refuse({.kind = kind}, kFull);
    CHECK(store.refusal() == ofTheTarget(AddonCode::PackOutput, kFull));
    CHECK(store.outside().entries.empty());
    CHECK(store.count(StoreCallKind::Remove) == (kind == StoreCallKind::Create ? 0 : 1));
    CHECK(store.count(StoreCallKind::MoveToFreeName) ==
          (kind == StoreCallKind::MoveToFreeName ? 1 : 0));
    CHECK(store.count(StoreCallKind::Write) <= (kind == StoreCallKind::Write ? 1 : 2));
    CHECK(store.exportTo(store.target()).has_value());
    checkWritten(store);
}

TEST_CASE("a folder that is not there cannot be written to and is not made", "[addons][store]") {
#ifdef _WIN32
    constexpr SystemRefusal kFolderAbsent{.number = 3};
#else
    constexpr SystemRefusal kFolderAbsent{.number = ENOENT};
#endif
    ExportStore store;
    ExportStore::laid(store);
    CHECK(store.refusalAt(store.at("nowhere/noise.gwad")) ==
          ofTheTarget(AddonCode::PackOutput, kFolderAbsent));
    CHECK_FALSE(std::filesystem::exists(store.at("nowhere")));
}

TEST_CASE("a target or a part's name that cannot be looked at cannot be written",
          "[addons][store]") {
    const bool isPart = GENERATE(false, true);
    CAPTURE(isPart);
    ExportStore store;
    ExportStore::laid(store).disk().answerLook(
        isPart ? store.part() : store.target(),
        {.presence = FilePresence::Unreadable, .length = 0, .refusal = kDenied});
    CHECK(store.refusal() == ofTheTarget(AddonCode::PackOutput, kDenied));
    CHECK(store.count(StoreCallKind::Create) == 0);
}

TEST_CASE("a step that another program holds up is waited for", "[addons][store]") {
    const StoreCallKind kind = GENERATE(StoreCallKind::Create, StoreCallKind::Read,
                                        StoreCallKind::Remove, StoreCallKind::MoveToFreeName);
    const usize refusals = GENERATE(kTriesToTheEnd - 1, kTriesToTheEnd);
    CAPTURE(kind, refusals);
    ExportStore store;
    test::ChosenCall chosen{.kind = kind};
    PackageExportRefusal expected = ofTheTarget(AddonCode::PackOutput, kDenied);
    if (kind == StoreCallKind::Read) {
        chosen.name = store.storedName();
        expected = ofTheStore(AddonCode::PackageUnreadable, kDenied);
    }
    ExportStore::laid(store).leftover("").disk().refuse(chosen, kDenied, refusals);
    if (refusals == kTriesToTheEnd) {
        CHECK(store.refusal() == expected);
    } else {
        CHECK(store.exportTo(store.target()).has_value());
        checkWritten(store);
    }
    CHECK(store.clock().pauses().size() == kTriesToTheEnd - 1);
}

TEST_CASE("a part file that cannot be read is not judged and stays", "[addons][store]") {
    const StoreCallKind kind = GENERATE(StoreCallKind::Open, StoreCallKind::Read);
    CAPTURE(kind);
    ExportStore store;
    ExportStore::laid(store).leftover("mine").disk().refuse({.kind = kind, .name = store.part()},
                                                            kFull);
    CHECK(store.refusal() == ofTheTarget(AddonCode::PackOutput, kFull));
    CHECK(readTextFile(store.part()) == "mine");
}

TEST_CASE("a folder that cannot be flushed does not undo a written export", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store).disk().refuse({.kind = StoreCallKind::FlushFolder}, kFull);
    CHECK(store.exportTo(store.target()).has_value());
    checkWritten(store);
}

TEST_CASE("an export that is broken off by an exception leaves no part file", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store).disk().refuseWhile({.kind = StoreCallKind::Write, .nth = 2}, kFull,
                                                []() -> bool { throw std::bad_alloc(); });
    CHECK_THROWS_AS(store.exportTo(store.target()), std::bad_alloc);
    CHECK(store.outside().entries.empty());
}

TEST_CASE("a stop at any step leaves no target or a whole one, and the next export succeeds",
          "[addons][store]") {
    const SamplePackage package = packageOf(kTwoChunks);
    const std::string whole = textOf(package);
    const std::optional<usize> left =
        GENERATE(std::optional<usize>(), std::optional<usize>(kChunk + 10));
    CAPTURE(left.has_value());
    const auto lay = [&](ExportStore& store) {
        ExportStore::laid(store);
        if (left) {
            store.leftover(whole.substr(0, *left));
        }
    };
    ExportStore undisturbed(package);
    lay(undisturbed);
    REQUIRE(undisturbed.exportTo(undisturbed.target()).has_value());
    const usize calls = undisturbed.disk().calls().size();

    using Stop = RecordingFileSystemProxy& (RecordingFileSystemProxy::*)(test::ChosenCall);
    for (const Stop stop :
         {&RecordingFileSystemProxy::stopBefore, &RecordingFileSystemProxy::stopWithin,
          &RecordingFileSystemProxy::stopAfter}) {
        for (usize call = 1; call <= calls; ++call) {
            CAPTURE(call);
            ExportStore store(package);
            lay(store);
            const FolderSnapshot home = FolderSnapshotBuilder::build(store.at("home"));
            PlatformStoreFileSystemAdapter platform;
            RecordingFileSystemProxy stopped(platform, store.root());
            (stopped.*stop)({.nth = call});
            store.exportWith(stopped, {.package = package.id, .target = store.target()});
            REQUIRE(stopped.isStopped());
            CHECK(FolderSnapshotBuilder::build(store.at("home")) == home);

            const bool isWritten = std::filesystem::exists(store.target());
            CHECK_FALSE((isWritten && std::filesystem::exists(store.part())));
            if (!isWritten) {
                CHECK(store.exportTo(store.target()).has_value());
            }
            checkWritten(store);
        }
    }
}

TEST_CASE("a refusal at any step leaves the store alone and no half target", "[addons][store]") {
    const SamplePackage package = packageOf(kTwoChunks);
    const std::string half = textOf(package).substr(0, 100);
    const SystemRefusal refusal = GENERATE(kDenied, kFull);
    CAPTURE(refusal.number);
    ExportStore undisturbed(package);
    ExportStore::laid(undisturbed).leftover(half);
    REQUIRE(undisturbed.exportTo(undisturbed.target()).has_value());
    const std::vector<StoreCall>& calls = undisturbed.disk().calls();

    for (const StoreCall& call : calls) {
        CAPTURE(call.number, call.kind);
        ExportStore store(package);
        ExportStore::laid(store).leftover(half).disk().refuse({.nth = call.number}, refusal,
                                                              kEndless);
        const FolderSnapshot home = FolderSnapshotBuilder::build(store.at("home"));
        const Answer answer = store.exportTo(store.target());
        CHECK(FolderSnapshotBuilder::build(store.at("home")) == home);
        CHECK(std::filesystem::exists(store.target()) == answer.has_value());
        if (answer) {
            checkWritten(store);
        } else if (std::filesystem::exists(store.part())) {
            CHECK(readTextFile(store.part()) ==
                  (call.kind == StoreCallKind::CompareLock ? textOf(package) : half));
        }
    }
}

TEST_CASE("a target is as long as its part file allows and no longer", "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store);
#ifdef _WIN32
    constexpr usize kLongestTarget = 254;
    constexpr usize kLongestSegment = 100;
    std::filesystem::path folder = store.at("out");
    while (folder.native().size() + kLongestSegment + 2 < kLongestTarget) {
        folder /= std::string(kLongestSegment, 'f');
    }
    std::filesystem::create_directories(folder);
    const usize longestName = kLongestTarget - folder.native().size() - 1;
#else
    const std::filesystem::path folder = store.at("out");
    constexpr usize kLongestName = 250;
    const usize longestName = kLongestName;
#endif
    const std::filesystem::path fits = folder / std::string(longestName, 'n');
    const std::filesystem::path tooLong = folder / std::string(longestName + 1, 'n');
    CHECK(store.refusalAt(tooLong) == ofTheTarget(AddonCode::StorePathTooLong));
    CHECK(store.count(StoreCallKind::Create) == 0);
    CHECK(store.exportTo(fits).has_value());
    CHECK(readTextFile(fits) == textOf(store.package()));
}

TEST_CASE("only the whole id of an add-on that is not being removed names it for an export",
          "[addons][store]") {
    ExportStore store;
    const SamplePackage walk = SamplePackage::of("walk");
    StoreFolderBuilder(store.root()).installed(store.package()).tombstone(walk).build();
    const std::string cut = store.package().id.substr(0, 63);
    for (const std::string& word : {walk.id, std::string("noise"), cut, std::string()}) {
        CAPTURE(word);
        CHECK(store.refusal({.package = word, .target = store.target()}) == unknown(word));
    }
    CHECK(store.outside().entries.empty());
}

TEST_CASE("without a store no add-on is known and none is made", "[addons][store]") {
    ExportStore store;
    CHECK(store.refusal() == unknown(store.package().id));
    CHECK_FALSE(std::filesystem::exists(store.root()));
}

TEST_CASE("from a damaged list only what reads soundly is exported", "[addons][store]") {
    ExportStore store;
    const SamplePackage walk = SamplePackage::of("walk");
    SampleEntry broken(walk);
    broken.state = "borrowed";
    StoreFolderBuilder(store.root())
        .installed(store.package())
        .entry(broken)
        .package("packages", walk)
        .build();
    CHECK(store.refusal({.package = walk.id, .target = store.target()}) ==
          ofTheStore(AddonCode::StoreDamaged));
    CHECK(store.exportTo(store.target()).has_value());
    checkWritten(store);
}

TEST_CASE("the list of a later game ends an export and tells the game it needs",
          "[addons][store]") {
    ExportStore store;
    StoreFolderBuilder(store.root())
        .file("index.json", R"({"schema":1,"minGame":[1,2,1],"packages":[]})")
        .build();
    PackageExportRefusal expected = ofTheStore(AddonCode::StoreNewer);
    expected.neededGame = VersionNumbers{1, 2, 1};
    CHECK(store.refusal() == expected);
}

TEST_CASE("a list that is held or not on this device ends an export with its condition",
          "[addons][store]") {
    const bool isHeld = GENERATE(false, true);
    CAPTURE(isHeld);
    ExportStore store;
    ExportStore::laid(store);
    if (isHeld) {
        store.disk().refuse({.kind = StoreCallKind::Open, .name = "index.json"}, kDenied, kEndless);
        CHECK(store.refusal() == ofTheStore(AddonCode::StoreIndexUnreadable, kDenied));
    } else {
        store.disk().answerLook(
            "index.json",
            {.presence = FilePresence::NotLocal, .length = 0, .refusal = std::nullopt});
        CHECK(store.refusal() == ofTheStore(AddonCode::StoreIndexNotLocal));
    }
}

TEST_CASE("a root that is out of reach or is no store ends an export with its code",
          "[addons][store]") {
    ExportStore store;
    ExportStore::laid(store).scratch().file("plain", "no folder").file("strange/a.txt", "a");
    const auto refusalOfRoot = [&](std::string_view named) {
        return store.refusal(
            {.package = store.package().id, .target = store.target(), .store = store.at(named)});
    };
    CHECK(refusalOfRoot("plain") == ofTheStore(AddonCode::StoreUnwritable));
    CHECK(refusalOfRoot("strange") == ofTheStore(AddonCode::StoreNotAStore));
    CHECK(refusalOfRoot("home/.gdl-launcher") == ofTheStore(AddonCode::StoreRootRefused));
#ifdef _WIN32
    CHECK(refusalOfRoot(std::string(196, 'a')) == ofTheStore(AddonCode::StorePathTooLong));
#endif
    store.disk().answerLook(".",
                            {.presence = FilePresence::Unreadable, .length = 0, .refusal = kFull});
    CHECK(store.refusal() == ofTheStore(AddonCode::StoreUnwritable, kFull));
    CHECK(store.outside().entries.empty());
}
