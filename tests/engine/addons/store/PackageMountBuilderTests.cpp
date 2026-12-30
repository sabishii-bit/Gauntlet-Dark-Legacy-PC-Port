#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>

#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PackageMountBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "LogCapture.h"
#include "ReadDenied.h"
#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using namespace std::chrono_literals;
using test::HostilePackageBuilder;
using test::SamplePackage;
using test::SampleTextFlyweight;
using test::StoreCallKind;

namespace {

using Bytes = std::vector<u8>;
using Depths = std::vector<IntakeDepth>;
using Preset = std::vector<StoredPresetField>;

#ifdef _WIN32
constexpr SystemRefusal kHeld{.number = 32};
constexpr SystemRefusal kBroken{.number = 23};
#else
constexpr SystemRefusal kHeld{.number = EACCES};
constexpr SystemRefusal kBroken{.number = EIO};
#endif

constexpr usize kEndless = 1'000;
constexpr usize kStages = 1;
constexpr u16 kThisRevision{PackageLimits::kIntakeRevision};
constexpr std::string_view kStoreName = "store";
constexpr std::array kBothStates{StoredState::Installed, StoredState::Received};

SamplePackage walkOf(std::string_view manifest, std::string_view stages) {
    SamplePackage package{.addon = "evening-walk",
                          .version = 0,
                          .bytes = HostilePackageBuilder()
                                       .part(SampleTextFlyweight::kManifestName, manifest)
                                       .part(SampleTextFlyweight::kStagesName, stages)
                                       .build()
                                       .bytes,
                          .id = {}};
    package.id =
        test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(package.bytes).build().id);
    return package;
}

SamplePackage eveningWalk() {
    return walkOf(SampleTextFlyweight::kWalk, SampleTextFlyweight::kStages);
}

SamplePackage walkWithUnsoundStages() {
    return walkOf(SampleTextFlyweight::kWalk,
                  SampleTextFlyweight::changed(SampleTextFlyweight::kStages, "base:G1", "dc:G1"));
}

StoredLabels labelsOfARefusedPackage() {
    StoredLabels labels;
    labels.api = 1;
    labels.title = "A Title";
    return labels;
}

struct ToldRetirement {
    PackageId id;
    AddonCode code = AddonCode::End;

    bool operator==(const ToldRetirement&) const = default;
};

class MountSample {
public:
    explicit MountSample(std::string_view name) : m_scratch(name), m_disk(m_system, root()) {
        test::StoreFolderBuilder(root()).build();
    }

    StoreEntry lay(const SamplePackage& package, StoredState state = StoredState::Installed) {
        StoreEntry entry(PackageIdTextAdapter::fromText(package.id).value(),
                         StoredAddonId::fromText(package.addon).value());
        PackageMemoryAdapter image(package.bytes);
        entry.labels =
            game::StoredLabelsBuilder::judgeOf("1.2.0")(image, IntakeDepth::Manifest, entry.id)
                .labels.value_or(labelsOfARefusedPackage());
        entry.intakeRevision = kThisRevision;
        entry.fileBytes = package.bytes.size();
        entry.state = state;
        entry.enabled = true;
        entry.addedDay = 20'000;
        entry.usedDay = 20'001;
        put(entry, package.bytes);
        return entry;
    }

    void put(const StoreEntry& entry, std::span<const u8> bytes) {
        m_scratch.file(std::string(kStoreName) + "/" + nameOf(entry).generic_string(),
                       std::string(bytes.begin(), bytes.end()));
    }

    PackageMountBuilder builder() {
        return {StoredPackageRuleChain(
                    StoreFolderFacade(m_disk, root()),
                    [this](PackageSource& source, IntakeDepth depth, const PackageId& id) {
                        m_depths.push_back(depth);
                        return m_judge(source, depth, id);
                    },
                    RefusalRetryStrategy(m_clock, RefusalPatience::TriesAgain)),
                RefusalRetryStrategy(m_playClock, RefusalPatience::TriesAgain), m_observer};
    }

    PackageMount mount(const StoreEntry& entry) {
        return builder().build(entry, m_stop.get_token());
    }

    static std::filesystem::path nameOf(const StoreEntry& entry) {
        const StoredPackageName name = StoredNameAdapter::packageName(entry.addon, entry.id);
        return std::filesystem::path(entry.state == StoredState::Installed ? "packages"
                                                                           : "received") /
               StoredNameAdapter::textOf(name);
    }
    std::filesystem::path root() const { return m_scratch.path() / kStoreName; }
    std::filesystem::path fileOf(const StoreEntry& entry) const { return root() / nameOf(entry); }
    test::FolderSnapshot picture() const { return test::FolderSnapshotBuilder::build(root()); }
    usize reads() const {
        return static_cast<usize>(
            std::ranges::count(m_disk.calls(), StoreCallKind::Read, &test::StoreCall::kind));
    }

    test::RecordingFileSystemProxy& disk() { return m_disk; }
    test::StoreClockProxy& clock() { return m_clock; }
    test::StoreClockProxy& playClock() { return m_playClock; }
    std::stop_source& stop() { return m_stop; }
    PackageJudge& judge() { return m_judge; }
    PackageMountBuilder::RetirementObserver& observer() { return m_observer; }
    const Depths& depths() const { return m_depths; }
    const std::vector<ToldRetirement>& told() const { return m_told; }

private:
    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_system;
    test::RecordingFileSystemProxy m_disk;
    test::StoreClockProxy m_clock;
    test::StoreClockProxy m_playClock;
    std::stop_source m_stop;
    PackageJudge m_judge = game::StoredLabelsBuilder::judgeOf("1.2.0");
    Depths m_depths;
    std::vector<ToldRetirement> m_told;
    PackageMountBuilder::RetirementObserver m_observer =
        [this](const PackageId& id, AddonCode code) { m_told.push_back({.id = id, .code = code}); };
};

StoreEntry withProblem(StoreEntry entry, std::string_view problem) {
    entry.problem = problem;
    return entry;
}

void checkKeptOut(const PackageMount& mount, const StoreEntry& before, AddonCode code,
                  std::string_view problem) {
    CHECK(mount.mounted == nullptr);
    CHECK((mount.keptOutBy == code));
    CHECK((mount.entry == withProblem(before, problem)));
    CHECK(mount.entry.keepsItsLimits());
}

class ExhaustedSourceProxy final : public PackageSource {
public:
    ExhaustedSourceProxy(PackageSource& subject, usize readsLeft) noexcept
        : m_subject(subject), m_readsLeft(readsLeft) {}

    SourceByteCount fileBytes() override { return m_subject.fileBytes(); }
    SourceByteCount read(std::span<u8> window) override {
        if (m_readsLeft == 0) {
            throw std::bad_alloc();
        }
        --m_readsLeft;
        return m_subject.read(window);
    }

private:
    PackageSource& m_subject;
    usize m_readsLeft;
};

class FailingCopyObserver {
public:
    FailingCopyObserver(const bool& fails, const std::function<void()>& failure) noexcept
        : m_fails(fails), m_failure(failure) {}
    FailingCopyObserver(const FailingCopyObserver& other)
        : m_fails(other.m_fails), m_failure(other.m_failure) {
        if (m_fails) {
            m_failure();
        }
    }
    FailingCopyObserver(FailingCopyObserver&&) noexcept = default;
    FailingCopyObserver& operator=(const FailingCopyObserver&) = delete;
    FailingCopyObserver& operator=(FailingCopyObserver&&) = delete;
    ~FailingCopyObserver() = default;

    void operator()(const PackageId& /*id*/, AddonCode /*code*/) const {}

private:
    const bool& m_fails;
    const std::function<void()>& m_failure;
};

} // namespace

TEST_CASE("an enabled package of either folder is taken into the game after one short read",
          "[addons][store]") {
    for (const StoredState state : kBothStates) {
        MountSample sample("mount-sound");
        const StoreEntry entry = sample.lay(eveningWalk(), state);
        const test::FolderSnapshot before = sample.picture();

        const PackageMount mount = sample.mount(entry);
        REQUIRE(mount.mounted != nullptr);
        CHECK_FALSE(mount.keptOutBy.has_value());
        CHECK((mount.entry == entry));
        CHECK((sample.depths() == Depths{IntakeDepth::Manifest}));
        CHECK((sample.picture() == before));

        const MountedAddon& addon = *mount.mounted;
        CHECK((addon.id == entry.id));
        CHECK(addon.addon == "evening-walk");
        CHECK((addon.origin ==
               (state == StoredState::Installed ? AddonOrigin::File : AddonOrigin::Room)));
        CHECK((addon.package->identity.id == entry.id));
        CHECK(addon.package->definitions.empty());
        CHECK(addon.settingValues == std::vector<s32>{2});
    }
}

TEST_CASE("a mounted package gives its parts from the file that was proven, whatever becomes of "
          "its name and of its builder",
          "[addons][store]") {
    MountSample sample("mount-parts");
    const StoreEntry entry = sample.lay(eveningWalk());
    const std::shared_ptr<const MountedAddon> mounted = sample.mount(entry).mounted;
    REQUIRE(mounted != nullptr);
    REQUIRE(std::filesystem::remove(sample.fileOf(entry)));

    const std::string_view stages = SampleTextFlyweight::kStages;
    CHECK((mounted->parts->readPart(kStages) == Bytes(stages.begin(), stages.end())));
    CHECK(sample.told().empty());
}

TEST_CASE("a part that cannot be read again while the game runs is told with its package",
          "[addons][store]") {
    MountSample sample("mount-retired");
    const StoreEntry entry = sample.lay(eveningWalk());
    const std::shared_ptr<const MountedAddon> mounted = sample.mount(entry).mounted;
    REQUIRE(mounted != nullptr);

    sample.disk().refuse({.kind = StoreCallKind::Read}, kHeld, 3);
    CHECK(mounted->parts->readPart(kStages).has_value());
    CHECK(sample.playClock().elapsed() == 600ms);
    CHECK(sample.clock().pauses().empty());
    CHECK(sample.told().empty());

    sample.disk().refuse({.kind = StoreCallKind::Read}, kBroken);
    CHECK_FALSE(mounted->parts->readPart(kStages).has_value());
    CHECK_FALSE(mounted->parts->readPart(kStages).has_value());
    CHECK((sample.told() ==
           std::vector<ToldRetirement>{{.id = entry.id, .code = AddonCode::PackageChanged}}));
}

TEST_CASE("one changed byte keeps a package out, and its file and its mark stay",
          "[addons][store]") {
    const SamplePackage sound =
        walkOf(SampleTextFlyweight::kWalk, std::string(2 * PackageLimits::kChunkBytes, 'x'));
    const usize manifestPlace =
        static_cast<usize>(std::ranges::find(sound.bytes, u8{'{'}) - sound.bytes.begin());
    for (const StoredState state : kBothStates) {
        for (const usize place : {usize{0}, manifestPlace, sound.bytes.size() - 1}) {
            INFO("byte " << place);
            MountSample sample("mount-changed");
            const StoreEntry entry = sample.lay(sound, state);
            CHECK(sample.mount(entry).mounted != nullptr);

            Bytes changed = sound.bytes;
            changed.at(place) ^= 1U;
            sample.put(entry, changed);
            const test::FolderSnapshot before = sample.picture();
            checkKeptOut(sample.mount(entry), entry, AddonCode::PackageCorrupt, "package.corrupt");
            CHECK((sample.picture() == before));
        }
    }
}

TEST_CASE("a package of another length is kept out before a byte of it is read",
          "[addons][store]") {
    MountSample sample("mount-length");
    const SamplePackage sound = eveningWalk();
    const StoreEntry entry = sample.lay(sound);
    Bytes longer = sound.bytes;
    longer.push_back(0);
    for (const Bytes& bytes : {longer, Bytes(sound.bytes.begin(), sound.bytes.end() - 1)}) {
        sample.put(entry, bytes);
        checkKeptOut(sample.mount(entry), entry, AddonCode::PackageCorrupt, "package.corrupt");
    }
    CHECK(sample.reads() == 0);
    CHECK(sample.depths().empty());
}

TEST_CASE("a package that this game refuses is kept out with the code of the refusal",
          "[addons][store]") {
    MountSample sample("mount-refused");
    const StoreEntry entry = sample.lay(
        walkOf(SampleTextFlyweight::changed(SampleTextFlyweight::kWalk, "\"api\":1", "\"api\":9"),
               SampleTextFlyweight::kStages));
    checkKeptOut(sample.mount(entry), entry, AddonCode::ApiNewer, "api.newer");
    CHECK(std::filesystem::exists(sample.fileOf(entry)));
}

TEST_CASE("a package that another revision of intake let in is read whole once, and then as ever",
          "[addons][store]") {
    for (const StoredState state : kBothStates) {
        for (const u16 revision : {u16{0}, u16{kThisRevision + 1}}) {
            MountSample sample("mount-revision");
            const StoreEntry entry = sample.lay(eveningWalk(), state);
            StoreEntry older = entry;
            older.intakeRevision = revision;

            const PackageMount first = sample.mount(older);
            CHECK(first.mounted != nullptr);
            CHECK((first.entry == entry));
            const PackageMount second = sample.mount(first.entry);
            CHECK(second.mounted != nullptr);
            CHECK((second.entry == entry));
            CHECK((sample.depths() == Depths{IntakeDepth::Full, IntakeDepth::Manifest}));
        }
    }
}

TEST_CASE("a refusal of the whole read keeps the file, the state, the mark and the revision",
          "[addons][store]") {
    for (const StoredState state : kBothStates) {
        MountSample sample("mount-revision-refused");
        StoreEntry entry = sample.lay(walkWithUnsoundStages(), state);
        CHECK(sample.mount(entry).mounted != nullptr);

        entry.intakeRevision = 0;
        const test::FolderSnapshot before = sample.picture();
        checkKeptOut(sample.mount(entry), entry, AddonCode::DefinitionField, "definition.field");
        CHECK((sample.picture() == before));
        CHECK((sample.depths() == Depths{IntakeDepth::Manifest, IntakeDepth::Full}));
    }
}

TEST_CASE("a package whose file is gone is told as missing, and its entry stays as it was",
          "[addons][store]") {
    for (const std::string_view problem : {"", "package.corrupt"}) {
        MountSample sample("mount-missing");
        const StoreEntry entry = withProblem(sample.lay(eveningWalk()), problem);
        REQUIRE(std::filesystem::remove(sample.fileOf(entry)));
        checkKeptOut(sample.mount(entry), entry, AddonCode::PackageMissing, problem);
    }
}

TEST_CASE("a link and a package that is not on this device are kept out without being opened",
          "[addons][store]") {
    const std::array answers{std::pair{FilePresence::Link, AddonCode::PackageNotRegular},
                             std::pair{FilePresence::NotLocal, AddonCode::PackageNotLocal}};
    const std::array<std::string_view, 2> problems{"package.not-regular", "package.not-local"};
    for (usize index = 0; index < answers.size(); ++index) {
        MountSample sample("mount-elsewhere");
        const StoreEntry entry = sample.lay(eveningWalk());
        sample.disk().answerLook(MountSample::nameOf(entry),
                                 {.presence = answers.at(index).first, .refusal = std::nullopt});
        checkKeptOut(sample.mount(entry), entry, answers.at(index).second, problems.at(index));
        CHECK(std::ranges::count(sample.disk().calls(), StoreCallKind::Open,
                                 &test::StoreCall::kind) == 0);
    }
}

TEST_CASE("a held package is kept out after the waiting, and the next one is mounted",
          "[addons][store]") {
    MountSample sample("mount-held");
    const StoreEntry held = sample.lay(eveningWalk());
    const StoreEntry free = sample.lay(SamplePackage::of("lantern"));
    sample.disk().refuse({.kind = StoreCallKind::Open, .name = MountSample::nameOf(held)}, kHeld,
                         kEndless);

    checkKeptOut(sample.mount(held), held, AddonCode::PackageUnreadable, "package.unreadable");
    CHECK(sample.clock().elapsed() == 8s);
    CHECK(sample.mount(free).mounted != nullptr);
}

TEST_CASE("a package that is really held is kept out until its holder lets it go",
          "[addons][store]") {
#ifndef _WIN32
    if (geteuid() == 0) {
        SKIP("permissions do not bind this user");
    }
#endif
    MountSample sample("mount-really-held");
    const StoreEntry entry = sample.lay(eveningWalk());
    PackageMount mount{.entry = entry};
    {
        const test::ReadDenied keeper(sample.fileOf(entry));
        mount = sample.mount(entry);
    }
    checkKeptOut(mount, entry, AddonCode::PackageUnreadable, "package.unreadable");
    const PackageMount next = sample.mount(mount.entry);
    CHECK(next.mounted != nullptr);
    CHECK((next.entry == entry));
}

TEST_CASE("the problem of an earlier run keeps nothing out and goes, and the last run stays",
          "[addons][store]") {
    MountSample sample("mount-problem");
    StoreEntry entry = sample.lay(eveningWalk());
    entry.lastRun = "stage.budget";
    const PackageMount mount = sample.mount(withProblem(entry, "package.corrupt"));
    CHECK(mount.mounted != nullptr);
    CHECK((mount.entry == entry));
}

TEST_CASE("labels that this game reads differently are corrected, and all else of the entry stays",
          "[addons][store]") {
    MountSample sample("mount-labels");
    StoreEntry entry = sample.lay(eveningWalk());
    const StoredLabels judged = entry.labels;
    entry.usedDay = 20'005;
    entry.settings = {{.name = "crowd", .value = 4}, {.name = "gone", .value = true}};
    entry.carried = {{.key = "agreed", .json = "7"}};
    entry.labels = {.version = {9, 9, 9},
                    .api = 7,
                    .draft = 7,
                    .lowestGame = {1, 0, 0},
                    .packageClass = PackageClass::Local,
                    .kinds = {"other"},
                    .title = "Other",
                    .author = "Other",
                    .summary = "Other",
                    .license = "Other",
                    .saveEffect = SaveEffect::None,
                    .preset = {}};

    StoreEntry corrected = entry;
    corrected.labels = judged;
    corrected.labels.saveEffect = SaveEffect::None;
    CHECK((sample.mount(entry).entry == corrected));

    entry.intakeRevision = 0;
    corrected.labels.saveEffect = judged.saveEffect;
    CHECK(judged.saveEffect == SaveEffect::Play);
    CHECK((sample.mount(entry).entry == corrected));
}

TEST_CASE("a field of a room preset that only another game knows outlives the correction",
          "[addons][store]") {
    MountSample sample("mount-preset");
    StoreEntry entry = sample.lay(SamplePackage::of("lantern"));
    REQUIRE((entry.labels.preset == Preset{{.name = "auto-aim", .value = true}}));
    entry.labels.preset = {{.name = "tide", .value = "high"}, {.name = "auto-aim", .value = false}};

    const Preset kept{{.name = "auto-aim", .value = true}, {.name = "tide", .value = "high"}};
    const PackageMount mount = sample.mount(entry);
    CHECK((mount.entry.labels.preset == kept));
    CHECK((sample.mount(mount.entry).entry == mount.entry));

    entry.labels.preset.clear();
    for (usize field = 0; field < StoreLimits::kMostPresetFields; ++field) {
        entry.labels.preset.push_back({.name = "field-" + std::to_string(field), .value = true});
    }
    REQUIRE(entry.keepsItsLimits());
    const PackageMount full = sample.mount(entry);
    CHECK((full.entry.labels.preset.front() == kept.front()));
    CHECK(full.entry.labels.preset.size() == StoreLimits::kMostPresetFields);
    CHECK(full.entry.keepsItsLimits());
}

TEST_CASE("a mounted add-on has the values the player chose, and a value that does not fit stays "
          "stored",
          "[addons][store]") {
    for (const auto& [value, number] : {std::pair{4, 4}, std::pair{99, 2}}) {
        MountSample sample("mount-settings");
        StoreEntry entry = sample.lay(eveningWalk(), StoredState::Received);
        entry.settings = {{.name = "crowd", .value = value}};
        PackageMount mount{.entry = entry};
        const std::vector<std::string> warnings =
            test::warningsWhile([&] { mount = sample.mount(entry); });
        REQUIRE(mount.mounted != nullptr);
        CHECK(mount.mounted->settingValues == std::vector<s32>{number});
        CHECK((mount.entry == entry));
        CHECK(warnings.empty() == (value == number));
    }
}

TEST_CASE("too little memory at any read of a package keeps out that package alone",
          "[addons][store]") {
    MountSample sample("mount-memory");
    const StoreEntry entry = sample.lay(
        walkOf(SampleTextFlyweight::kWalk, std::string(2 * PackageLimits::kChunkBytes, 'x')));
    const PackageJudge judge = sample.judge();
    usize readsLeft = 0;
    sample.judge() = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
        ExhaustedSourceProxy exhausted(source, readsLeft);
        return judge(exhausted, depth, id);
    };
    PackageMount mount = sample.mount(entry);
    while (mount.mounted == nullptr && readsLeft < kEndless) {
        checkKeptOut(mount, entry, AddonCode::IntakeMemory, "intake.memory");
        ++readsLeft;
        mount = sample.mount(entry);
    }
    CHECK(readsLeft >= 3);
    CHECK(mount.mounted != nullptr);
    CHECK((mount.entry == entry));
}

TEST_CASE("nothing that is thrown after the proof leaves the mount", "[addons][store]") {
    const std::array<std::pair<std::function<void()>, AddonCode>, 2> failures{
        std::pair{[] { throw std::bad_alloc(); }, AddonCode::IntakeMemory},
        std::pair{[] { throw std::runtime_error("broken"); }, AddonCode::IntakeInternal}};
    const std::array<std::string_view, 2> problems{"intake.memory", "intake.internal"};
    for (usize index = 0; index < failures.size(); ++index) {
        MountSample sample("mount-thrown");
        const StoreEntry entry = sample.lay(eveningWalk());
        bool fails = false;
        sample.observer() = FailingCopyObserver(fails, failures.at(index).first);
        const PackageMountBuilder builder = sample.builder();
        fails = true;
        checkKeptOut(builder.build(entry), entry, failures.at(index).second, problems.at(index));
        fails = false;
        CHECK(builder.build(entry).mounted != nullptr);
    }
}

TEST_CASE("a request to stop gives neither an add-on nor a code and leaves the entry alone",
          "[addons][store]") {
    MountSample sample("mount-stopped");
    StoreEntry entry = withProblem(sample.lay(eveningWalk()), "package.corrupt");
    entry.intakeRevision = 0;
    const PackageJudge judge = sample.judge();
    sample.judge() = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
        sample.stop().request_stop();
        return judge(source, depth, id);
    };
    const PackageMount mount = sample.mount(entry);
    CHECK(mount.mounted == nullptr);
    CHECK_FALSE(mount.keptOutBy.has_value());
    CHECK((mount.entry == entry));
    CHECK(sample.reads() == 0);
}
