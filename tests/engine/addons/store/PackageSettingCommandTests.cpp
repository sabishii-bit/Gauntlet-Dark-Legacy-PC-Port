#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageSettingCommand.h"
#include "engine/addons/store/PlannedCallsBuilder.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

using namespace gdl;
using namespace gdl::test::recovered;
using test::FolderSnapshot;
using test::PlannedCallsBuilder;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreActEnd;
using test::StoreCallKind;
using test::StoreFolderBuilder;
using test::opened::OpenedStoreFixture;

namespace {

using Adjustment = Expected<AdjustedPackage, PackageSettingRefusal>;
using Settings = std::vector<StoredSetting>;

const std::vector<test::StepComplaint> kNoComplaints;

constexpr std::string_view kPreset = R"({"kind":"room-preset","name":"rules","auto-aim":true})";
constexpr std::string_view kMissingDefinition =
    R"({"kind":"stage-list","name":"walkers","list":"shared/stages.json"})";

SamplePackage packageProviding(std::string_view provided, std::string_view stages = "") {
    test::HostilePackageBuilder builder;
    builder.part(
        "addon.json",
        std::format(R"({{"format":1,"id":"bell","version":[1,0,3],"api":1,"draft":1,)"
                    R"("title":"Lantern Room","uses":[],"provides":[{}],"settings":[)"
                    R"({{"name":"dark","scope":"player","type":"boolean","default":true}},)"
                    R"({{"name":"crowd","scope":"room","type":"integer","min":-4,"max":4,)"
                    R"("default":2}},{{"name":"pace","scope":"room","type":"choice",)"
                    R"("choices":["fast","even"],"default":"even"}}]}})",
                    provided));
    if (!stages.empty()) {
        builder.part("shared/stages.json", stages);
    }
    SamplePackage package{.addon = "bell", .version = 3, .bytes = builder.build().bytes, .id = {}};
    package.id =
        test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(package.bytes).build().id);
    return package;
}

const SamplePackage& bell() {
    static const SamplePackage kPackage = packageProviding(kPreset);
    return kPackage;
}

PackageId idOf(const SamplePackage& package) {
    return PackageIdTextAdapter::fromText(package.id).value();
}

Adjustment set(OpenStore& store, std::string_view name, std::string_view value,
               std::string_view package = "bell") {
    return PackageSettingCommand(store).execute({.package = package, .name = name, .value = value});
}

void checkDone(const Adjustment& adjustment, bool changed) {
    REQUIRE(adjustment.has_value());
    CHECK(*adjustment == AdjustedPackage{.id = idOf(bell()), .changed = changed});
}

PackageRefusal reasonOf(const Adjustment& adjustment) {
    REQUIRE_FALSE(adjustment.has_value());
    REQUIRE(std::holds_alternative<PackageRefusal>(adjustment.error()));
    return std::get<PackageRefusal>(adjustment.error());
}

PackageRefusal unfit(std::string_view name, AddonWord reason) {
    return {.code = AddonCode::SettingValue,
            .values = {RefusalValue::ofText(name), RefusalValue::ofWord(reason)}};
}

class SettledStore : public OpenedStoreFixture {
public:
    explicit SettledStore(const test::recovered::Edit& edit = {}) {
        const SampleEntry entry = entryOf(bell(), edit);
        builder()
            .entry(entryOf(walk(), settle))
            .package("packages", walk())
            .entry(entry)
            .package(entry.state == "received" ? "received" : "packages", bell())
            .installed(cave());
        m_opened = open().store;
        REQUIRE(m_opened != nullptr);
    }

    OpenStore& opened() { return *m_opened; }
    const StoreEntry& entry() const { return m_opened->index().entries.at(1); }

    void checkOnlyTheSettingsChanged(const StoreIndexMemento& former, Settings settings) const {
        StoreIndexMemento expected = former;
        expected.entries.at(1).settings = std::move(settings);
        CHECK(m_opened->index() == expected);
        CHECK(list() == expected);
    }

private:
    std::unique_ptr<OpenStore> m_opened;
};

void keepSettings(SampleEntry& entry) {
    entry.settings = {{.name = "gone", .json = "true"},
                      {.name = "crowd", .json = "3"},
                      {.name = "pace", .json = "7"}};
    entry.problem = "package.corrupt";
    entry.lastRun = "package.changed";
    entry.carried = {{.name = "later", .json = "[1,2]"}};
}

} // namespace

TEST_CASE("a setting is stored as a switch, a number or the name of a choice", "[addons][store]") {
    const bool isReceived = GENERATE(false, true);
    CAPTURE(isReceived);
    SettledStore store(
        [&](SampleEntry& entry) { entry.state = isReceived ? "received" : "installed"; });
    const StoreIndexMemento former = store.opened().index();
    const usize publishes = store.publishes();
    checkDone(set(store.opened(), "dark", "false"), true);
    checkDone(set(store.opened(), "crowd", "-4", bell().id), true);
    checkDone(set(store.opened(), "pace", "fast"), true);
    store.checkOnlyTheSettingsChanged(former, {{"dark", false}, {"crowd", -4}, {"pace", "fast"}});
    CHECK(store.publishes() == publishes + 3);
    checkDone(set(store.opened(), "dark", "true"), true);
    store.checkOnlyTheSettingsChanged(former, {{"dark", true}, {"crowd", -4}, {"pace", "fast"}});
}

TEST_CASE("a value equal to the default is stored, and the same value again writes nothing",
          "[addons][store]") {
    const auto [name, value] = GENERATE(values<std::pair<std::string_view, std::string_view>>(
        {{"dark", "true"}, {"crowd", "2"}, {"pace", "even"}}));
    CAPTURE(name);
    SettledStore store;
    checkDone(set(store.opened(), name, value), true);
    REQUIRE(store.entry().settings.size() == 1);
    CHECK(store.entry().settings.front().name == name);
    CHECK(store.list() == store.opened().index());
    const FolderSnapshot before = store.picture();
    const usize publishes = store.publishes();
    checkDone(set(store.opened(), name, value), false);
    CHECK(store.publishes() == publishes);
    CHECK(store.picture() == before);
}

TEST_CASE("a new value takes the place of the stored one, and all else of the entry stays",
          "[addons][store]") {
    SettledStore store(keepSettings);
    const StoreIndexMemento former = store.opened().index();
    checkDone(set(store.opened(), "crowd", "4"), true);
    store.checkOnlyTheSettingsChanged(former, {{"gone", true}, {"crowd", 4}, {"pace", 7}});
    checkDone(set(store.opened(), "pace", "even"), true);
    store.checkOnlyTheSettingsChanged(former, {{"gone", true}, {"crowd", 4}, {"pace", "even"}});
}

TEST_CASE("a value that a setting does not take is refused with the reason", "[addons][store]") {
    const auto [name, value, reason] =
        GENERATE(values<std::tuple<std::string_view, std::string_view, AddonWord>>(
            {{"dark", "1", AddonWord::Type},
             {"crowd", "+1", AddonWord::Type},
             {"crowd", "5", AddonWord::Bounds},
             {"pace", "0", AddonWord::Choice}}));
    CAPTURE(name, value);
    SettledStore store(keepSettings);
    const FolderSnapshot before = store.picture();
    CHECK(reasonOf(set(store.opened(), name, value)) == unfit(name, reason));
    CHECK(store.picture() == before);
}

TEST_CASE("a setting that the package does not declare is refused, also when a value is stored",
          "[addons][store]") {
    const std::string_view name = GENERATE("crowed", "crow", "gone", "");
    CAPTURE(name);
    SettledStore store(keepSettings);
    const FolderSnapshot before = store.picture();
    CHECK(reasonOf(set(store.opened(), name, "true")) ==
          PackageRefusal{.code = AddonCode::SettingUndeclared,
                         .values = {RefusalValue::ofText(name)}});
    CHECK(store.picture() == before);
}

TEST_CASE("a word that names no single add-on is refused before a package is read",
          "[addons][store]") {
    OpenedStoreFixture store;
    store.builder().installed(bell()).switchedOn(walk()).installed(laterWalk());
    const StoreOpening opening = store.open();
    REQUIRE(opening.store != nullptr);
    const usize calls = store.disk().calls().size();
    const Adjustment unknown = set(*opening.store, "dark", "true", "lamp");
    REQUIRE_FALSE(unknown.has_value());
    CHECK(unknown.error() ==
          PackageSettingRefusal(EntryWordRefusal{.code = AddonCode::StoreUnknownPackage}));
    const Adjustment ambiguous = set(*opening.store, "dark", "true", "walk");
    REQUIRE_FALSE(ambiguous.has_value());
    CHECK(ambiguous.error() ==
          PackageSettingRefusal(EntryWordRefusal{.code = AddonCode::StoreAmbiguousId, .found = 2}));
    CHECK(store.disk().calls().size() == calls);
}

TEST_CASE("a package that is no longer the installed one takes no value and keeps its entry",
          "[addons][store]") {
    SettledStore store(keepSettings);
    const std::string name = in("packages", bell());
    PackageRefusal expected{.code = AddonCode::PackageCorrupt};
    SECTION("one byte of it is another one") {
        const SamplePackage changed = withOtherBytes(bell());
        store.scratch().file("store/" + name,
                             std::string(changed.bytes.begin(), changed.bytes.end()));
    }
    SECTION("it is longer") {
        store.scratch().file("store/" + name,
                             std::string(bell().bytes.begin(), bell().bytes.end()) + "x");
    }
    SECTION("its file is gone") {
        std::filesystem::remove(store.root() / name);
        expected.code = AddonCode::PackageMissing;
    }
    SECTION("the system does not open it") {
        store.disk().refuse({.kind = StoreCallKind::Open, .name = name}, kDenied, kTriesToTheEnd);
        expected = {.code = AddonCode::PackageUnreadable,
                    .values = {RefusalValue::ofInteger(kDenied.number)}};
    }
    const FolderSnapshot before = store.picture();
    const StoreIndexMemento former = store.opened().index();
    CHECK(reasonOf(set(store.opened(), "crowd", "4")) == expected);
    CHECK(store.opened().index() == former);
    CHECK(store.picture() == before);
}

TEST_CASE("only the manifest of a package is asked, and with the hash of its entry",
          "[addons][store]") {
    OpenedStoreFixture store;
    const SamplePackage broken = packageProviding(kMissingDefinition, "no list");
    store.builder().installed(broken);
    std::vector<std::pair<IntakeDepth, PackageId>> asked;
    StoreMeans means = store.means();
    const PackageJudge judge = means.judge;
    means.judge = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
        asked.emplace_back(depth, id);
        return judge(source, depth, id);
    };
    store.builder().build();
    const StoreOpening opening =
        StoreOpenFacade(means, test::opened::installationBeside(store.root()))
            .open({.named = store.root()});
    REQUIRE(opening.store != nullptr);
    REQUIRE(asked.empty());
    const Adjustment adjustment = set(*opening.store, "crowd", "1");
    REQUIRE(adjustment.has_value());
    CHECK(adjustment->changed);
    CHECK(asked ==
          std::vector<std::pair<IntakeDepth, PackageId>>{{IntakeDepth::Manifest, idOf(broken)}});
}

TEST_CASE("a value beyond the most settings of an entry is not written, and one in a full entry is",
          "[addons][store]") {
    SettledStore store([](SampleEntry& entry) {
        entry.settings = {{.name = "crowd", .json = "1"}};
        while (entry.settings.size() < StoreLimits::kMostEntrySettings) {
            entry.settings.push_back(
                {.name = std::format("later-{}", entry.settings.size()), .json = "1"});
        }
    });
    const FolderSnapshot before = store.picture();
    const Adjustment refused = set(store.opened(), "dark", "true");
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() ==
          PackageSettingRefusal(PublishRefusal{.code = AddonCode::StoreUnpublishable}));
    CHECK(store.picture() == before);
    checkDone(set(store.opened(), "crowd", "4"), true);
}

TEST_CASE("a value that cannot be written is told and leaves the former one", "[addons][store]") {
    SettledStore store(keepSettings);
    const StoreIndexMemento former = store.opened().index();
    const FolderSnapshot before = store.picture();
    store.disk().refuse({.kind = StoreCallKind::Flush}, kFull);
    const Adjustment refused = set(store.opened(), "crowd", "4");
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() ==
          PackageSettingRefusal(PublishRefusal{.step = PublishStep::Flush, .refusal = kFull}));
    CHECK(store.opened().index() == former);
    CHECK(store.picture() == before);
    checkDone(set(store.opened(), "crowd", "4"), true);
}

TEST_CASE("a setting that stops or is refused at any step leaves the former value or the new one",
          "[addons][store]") {
    const std::string name = in("packages", bell());
    PlannedCallsBuilder calls;
    calls.opensASettledStore();
    calls
        .endsWith("package.unreadable",
                  {{.kind = StoreCallKind::List, .names = "packages", .tries = kTriesToTheEnd}})
        .endsWith("package.unreadable", PlannedCallsBuilder::hashOf(name))
        .publishes();
    const auto lay = [](const std::filesystem::path& root) {
        StoreFolderBuilder(root)
            .entry(entryOf(walk(), settle))
            .package("packages", walk())
            .installed(bell())
            .file("notes.txt", "mine")
            .build();
    };
    const auto act = [](OpenStore& store) -> StoreActEnd {
        const Adjustment adjustment = set(store, "crowd", "4");
        if (adjustment) {
            return {.succeeds = true, .code = ""};
        }
        const AddonCode code =
            std::visit([](const auto& refusal) { return refusal.code; }, adjustment.error());
        return {.succeeds = false, .code = std::string(AddonCodeFlyweight::row(code).spelling)};
    };
    const test::StepReport report =
        test::StoreStepIterator::iterate(test::opened::planOfOnePublish(lay, act, calls.all()));
    CHECK(report.complaints == kNoComplaints);
    CHECK(report.runs > 3 * calls.all().size());
}
