#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/StoreEntryBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using test::HostilePackageBuilder;
using test::SampleTextFlyweight;

namespace {

constexpr u32 kToday = 20'816;
constexpr std::string_view kSmallest =
    R"({"format":1,"id":"abc","version":[0,0,1],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"r","auto-aim":false}]})";
constexpr std::string_view kEveryFact =
    R"({"format":1,"id":"evening-walk","version":[1,2,65535],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0",)"
    R"("game":{"min":[1,1,4]},"uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"},)"
    R"({"kind":"room-preset","name":"rules","difficulty":"hard","auto-aim":false}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":1,"max":4,"default":2}]})";

class ArrivedSample {
public:
    explicit ArrivedSample(const HostilePackageBuilder& builder)
        : m_bytes(builder.build().bytes),
          m_id(PackageIdTextAdapter::fromText(test::PlainIdentityBuilder::hexText(
                                                  test::PlainIdentityBuilder(m_bytes).build().id))
                   .value()) {
        PackageMemoryAdapter source(m_bytes);
        m_judged = game::StoredLabelsBuilder::judgeOf("1.2.0")(source, IntakeDepth::Full, m_id);
        REQUIRE(m_judged.result.accepted.has_value());
        REQUIRE(m_judged.labels.has_value());
    }

    const PackageId& id() const { return m_id; }
    u64 fileBytes() const { return m_bytes.size(); }
    AcceptedPackage& package() { return m_judged.result.accepted.value(); }
    const StoredLabels& labels() const { return m_judged.labels.value(); }

    ArrivedPackage arrived() {
        return {
            .package = package(), .labels = labels(), .fileBytes = fileBytes(), .today = kToday};
    }

private:
    std::vector<u8> m_bytes;
    PackageId m_id;
    JudgedPackage m_judged;
};

ArrivedSample smallest() {
    return ArrivedSample(
        HostilePackageBuilder().part(SampleTextFlyweight::kManifestName, kSmallest));
}

ArrivedSample withEveryFact() {
    return ArrivedSample(HostilePackageBuilder()
                             .part(SampleTextFlyweight::kManifestName, kEveryFact)
                             .part(SampleTextFlyweight::kStagesName, SampleTextFlyweight::kStages));
}

} // namespace

TEST_CASE("the smallest package that is installed gives an entry in which nothing is made up",
          "[addons][store]") {
    ArrivedSample sample = smallest();
    StoreEntry expected(sample.id(), StoredAddonId::fromText("abc").value());
    expected.labels = {.version = {0, 0, 1},
                       .api = 1,
                       .draft = 1,
                       .lowestGame = {0, 0, 0},
                       .packageClass = PackageClass::Shared,
                       .kinds = {"room-preset"},
                       .title = "A",
                       .author = "",
                       .summary = "",
                       .license = "",
                       .saveEffect = SaveEffect::Play,
                       .preset = {{"auto-aim", false}}};
    expected.intakeRevision = 1;
    expected.fileBytes = sample.fileBytes();
    expected.state = StoredState::Installed;
    expected.addedDay = kToday;
    expected.usedDay = kToday;

    CHECK((StoreEntryBuilder::buildInstalled(sample.arrived()) == expected));
}

TEST_CASE("a package with every fact that was found in a folder gives an adopted entry",
          "[addons][store]") {
    ArrivedSample sample = withEveryFact();
    StoreEntry expected(sample.id(), StoredAddonId::fromText("evening-walk").value());
    expected.labels = {.version = {1, 2, 65535},
                       .api = 1,
                       .draft = 1,
                       .lowestGame = {1, 1, 4},
                       .packageClass = PackageClass::Shared,
                       .kinds = {"room-preset", "stage-list"},
                       .title = "Evening Walk",
                       .author = "Sample Author",
                       .summary = "A few walkers after two minutes.",
                       .license = "CC0-1.0",
                       .saveEffect = SaveEffect::Play,
                       .preset = {{"difficulty", "hard"}, {"auto-aim", false}}};
    expected.intakeRevision = 1;
    expected.fileBytes = sample.fileBytes();
    expected.state = StoredState::Received;
    expected.adopted = true;
    expected.addedDay = kToday;
    expected.usedDay = kToday;

    CHECK((StoreEntryBuilder::buildAdopted(sample.arrived()) == expected));
}

TEST_CASE("a new entry is switched off and has neither a setting nor a mark", "[addons][store]") {
    ArrivedSample sample = withEveryFact();
    for (const std::optional<StoreEntry>& entry :
         {StoreEntryBuilder::buildInstalled(sample.arrived()),
          StoreEntryBuilder::buildAdopted(sample.arrived())}) {
        REQUIRE(entry.has_value());
        CHECK_FALSE(entry->enabled);
        CHECK_FALSE(entry->removing);
        CHECK(entry->settings.empty());
        CHECK(entry->problem.empty());
        CHECK(entry->lastRun.empty());
        CHECK(entry->carried.empty());
    }
}

TEST_CASE("a revision of intake that the list cannot hold gives no entry and is not cut",
          "[addons][store]") {
    ArrivedSample sample = smallest();
    sample.package().intakeRevision = 0xFFFF;
    const std::optional<StoreEntry> highest = StoreEntryBuilder::buildInstalled(sample.arrived());
    REQUIRE(highest.has_value());
    CHECK(highest->intakeRevision == 0xFFFF);

    sample.package().intakeRevision = 0x1'0001;
    CHECK_FALSE(StoreEntryBuilder::buildInstalled(sample.arrived()).has_value());
    CHECK_FALSE(StoreEntryBuilder::buildAdopted(sample.arrived()).has_value());
}

TEST_CASE("facts past the bounds of the list give no entry", "[addons][store]") {
    ArrivedSample sample = smallest();
    ArrivedPackage empty = sample.arrived();
    empty.fileBytes = 0;
    CHECK_FALSE(StoreEntryBuilder::buildInstalled(empty).has_value());

    ArrivedPackage late = sample.arrived();
    late.today = StoreLimits::kLatestDay;
    CHECK(StoreEntryBuilder::buildInstalled(late).has_value());
    ++late.today;
    CHECK_FALSE(StoreEntryBuilder::buildInstalled(late).has_value());

    const AcceptedPackage nameless;
    CHECK_FALSE(
        StoreEntryBuilder::buildAdopted(
            {.package = nameless, .labels = sample.labels(), .fileBytes = 1, .today = kToday})
            .has_value());
}

TEST_CASE("a proven package renews what its entry says of it and nothing that is the player's",
          "[addons][store]") {
    ArrivedSample sample = withEveryFact();
    StoreEntry stored = StoreEntryBuilder::buildAdopted(sample.arrived()).value();
    stored.enabled = true;
    stored.settings = {{.name = "crowd", .value = 4}};
    stored.lastRun = "ok";
    stored.usedDay = kToday - 1;
    stored.carried = {{.key = "later", .json = "7"}};
    StoreEntry expected = stored;

    stored.labels.title = "Other";
    stored.labels.saveEffect = SaveEffect::None;
    stored.labels.preset = {{.name = "tide", .value = "high"}, {.name = "auto-aim", .value = true}};
    stored.intakeRevision = 0;
    stored.problem = "package.corrupt";
    expected.labels.preset.push_back({.name = "tide", .value = "high"});
    CHECK(sample.labels().saveEffect == SaveEffect::Play);
    CHECK((StoreEntryBuilder::buildProven(stored, sample.labels(), IntakeDepth::Full) == expected));

    expected.labels.saveEffect = SaveEffect::None;
    CHECK((StoreEntryBuilder::buildProven(stored, sample.labels(), IntakeDepth::Manifest) ==
           expected));
}
