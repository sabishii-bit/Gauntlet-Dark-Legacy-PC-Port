#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/core/Types.h"

#include "game/addons/FolderRecipeFactory.h"
#include "game/addons/GameIntakeFacade.h"
#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/StoredLabelsBuilder.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/ArrivalLimits.h"
#include "game/addons/play/PlayableAddonBuilder.h"

using namespace gdl;
using game::ArrivalLimits;
using game::ListedStage;
using game::PlayableAddon;
using game::PlayableAddonBuilder;
using game::PlayableReading;
using game::StageList;
using game::StageListEntry;
using test::HostilePackageBuilder;
using test::SamplePackage;
using test::SampleTextFlyweight;

namespace {

using Bytes = std::vector<u8>;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kAddon = "evening-walk";
constexpr std::string_view kPresetAlone =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":false}]})";
constexpr usize kMostStagesOfAList = 64;
constexpr usize kMostEntriesOfAStage = 256;
constexpr usize kFirstNumberOfTwoDigits = 10;

PackageId idOf(const Bytes& package) {
    const std::string text =
        test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(package).build().id);
    return PackageIdTextAdapter::fromText(text).value();
}

Bytes walkWith(std::string_view manifest, std::string_view stages) {
    return HostilePackageBuilder()
        .part(SampleTextFlyweight::kManifestName, manifest)
        .part(SampleTextFlyweight::kStagesName, stages)
        .build()
        .bytes;
}

Bytes walk() {
    return walkWith(SampleTextFlyweight::kWalk, SampleTextFlyweight::kStages);
}

Bytes presetAlone() {
    return HostilePackageBuilder()
        .part(SampleTextFlyweight::kManifestName, kPresetAlone)
        .build()
        .bytes;
}

std::string manifestListing(std::span<const std::string> parts) {
    std::string provided;
    for (const std::string& part : parts) {
        provided += provided.empty() ? "" : ",";
        provided += R"({"kind":"stage-list","name":")";
        provided += part;
        provided += R"(","list":"shared/)";
        provided += part;
        provided += R"(.json"})";
    }
    return R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"A",)"
           R"("uses":[],"provides":[)" +
           provided + R"(],"palette":[{"name":"w","kind":"enemy","ref":"base:enemies#GRU"}]})";
}

std::string stagesPlacing(usize stages, usize entriesOfEach) {
    std::string entries;
    for (usize entry = 0; entry < entriesOfEach; ++entry) {
        entries += entry == 0 ? "" : ",";
        entries += R"({"id":"e)" + std::to_string(entry) + R"(","what":"w","point":[0,0,0]})";
    }
    std::string text;
    for (usize stage = 0; stage < stages; ++stage) {
        text += stage == 0 ? "" : ",";
        text += R"("base:S)" + std::to_string(kFirstNumberOfTwoDigits + stage) + R"(":[)" +
                entries + "]";
    }
    return R"({"format":1,"levels":{)" + text + "}}";
}

Bytes packageListing(const std::vector<std::string>& inTheManifest,
                     const std::vector<std::pair<std::string, std::string>>& stagesOfParts) {
    HostilePackageBuilder package;
    package.part(SampleTextFlyweight::kManifestName, manifestListing(inTheManifest));
    for (const auto& [part, stages] : stagesOfParts) {
        package.part("shared/" + part + ".json", stages);
    }
    return package.build().bytes;
}

Bytes packageOfFullLists(usize lists) {
    const std::string stages = stagesPlacing(kMostStagesOfAList, kMostEntriesOfAStage);
    std::vector<std::string> names;
    std::vector<std::pair<std::string, std::string>> parts;
    for (usize list = 0; list < lists; ++list) {
        names.push_back("list-" + std::string(1, static_cast<char>('a' + list)));
        parts.emplace_back(names.back(), stages);
    }
    return packageListing(names, parts);
}

PlayableReading readingOf(const Bytes& package, AddonOrigin origin = AddonOrigin::File) {
    PackageMemoryAdapter source(package);
    return PlayableAddonBuilder::build(source, idOf(package), kGameVersion, origin);
}

PlayableReading readingWithin(const Bytes& package, u64 mostEntryBytes) {
    PackageMemoryAdapter source(package);
    return PlayableAddonBuilder::build(source, idOf(package), kGameVersion, AddonOrigin::File,
                                       mostEntryBytes);
}

PlayableAddon addonOf(PlayableReading reading) {
    REQUIRE(reading.judged.result.refusal == std::nullopt);
    REQUIRE(reading.addon.has_value());
    PlayableAddon addon = std::move(reading.addon).value();
    REQUIRE(addon.package != nullptr);
    return addon;
}

PackageRefusal refusalOf(PlayableReading reading) {
    CHECK_FALSE(reading.judged.result.accepted.has_value());
    CHECK_FALSE(reading.judged.labels.has_value());
    CHECK_FALSE(reading.addon.has_value());
    REQUIRE(reading.judged.result.refusal.has_value());
    return std::move(reading.judged.result.refusal).value();
}

usize entriesOf(const PlayableAddon& addon) {
    usize entries = 0;
    for (const StageList& list : addon.stageLists) {
        for (const ListedStage& stage : list.stages) {
            entries += stage.entries.size();
        }
    }
    return entries;
}

StageListEntry walkersOfTheSample() {
    StageListEntry entry;
    entry.id = game::StageEntryName("first");
    entry.after = 1'200'000;
    entry.count = 3;
    entry.point = {100'000, 0, -45'000};
    return entry;
}

MountedAddon mountedFrom(const Bytes& package) {
    PackageMemoryAdapter source(package);
    JudgedPackage judged = game::StoredLabelsBuilder::judgeOf(std::string(kGameVersion))(
        source, IntakeDepth::Manifest, idOf(package));
    REQUIRE(judged.result.accepted.has_value());
    MountedAddon mounted;
    mounted.id = idOf(package);
    mounted.addon = kAddon;
    mounted.origin = AddonOrigin::Room;
    mounted.package =
        std::make_shared<const AcceptedPackage>(std::move(judged.result.accepted).value());
    return mounted;
}

class StoredAddon {
public:
    explicit StoredAddon(const Bytes& package)
        : m_scratch("playable-addon"), m_package{.addon = std::string(kAddon),
                                                 .version = 1,
                                                 .bytes = package,
                                                 .id = packageIdText(idOf(package))} {}

    StoredPackageProof readFrom(const Bytes& onTheDisk) {
        SamplePackage laid = m_package;
        laid.bytes = onTheDisk;
        const auto root = m_scratch.path() / "store";
        test::StoreFolderBuilder(root).package("packages", laid).build();
        StoreEntry entry(idOf(m_package.bytes), StoredAddonId::fromText(m_package.addon).value());
        entry.fileBytes = m_package.bytes.size();
        entry.state = StoredState::Installed;
        const StoredPackageRuleChain rules(
            StoreFolderFacade(m_disk, root),
            [this](PackageSource& source, IntakeDepth, const PackageId& expectedId) {
                m_reading = PlayableAddonBuilder::build(source, expectedId, kGameVersion,
                                                        AddonOrigin::File);
                return m_reading.judged;
            },
            RefusalRetryStrategy(m_clock));
        return rules.prove(entry, IntakeDepth::Definitions);
    }

    const PlayableReading& reading() const { return m_reading; }

private:
    test::HostileFolderBuilder m_scratch;
    SamplePackage m_package;
    PlatformStoreFileSystemAdapter m_disk;
    test::StoreClockProxy m_clock;
    PlayableReading m_reading;
};

} // namespace

TEST_CASE("a package is read into its lists, its name and its origin", "[game][addons][play]") {
    const Bytes package = walk();
    PlayableReading reading = readingOf(package, AddonOrigin::Room);
    REQUIRE(reading.judged.result.accepted.has_value());
    CHECK(reading.judged.result.accepted.value().definitions.size() == 1);
    game::GameIntakeFacade game(kGameVersion);
    const IntakeTables tables = game.tables();
    CHECK(reading.judged.labels ==
          game::StoredLabelsBuilder::build(reading.judged.result.accepted.value(),
                                           tables.manifest.kinds));

    const PlayableAddon addon = addonOf(std::move(reading));
    CHECK(addon.id == idOf(package));
    CHECK(addon.addon == kAddon);
    CHECK(addon.origin == AddonOrigin::Room);
    CHECK(addon.package->identity.id == addon.id);
    CHECK(addon.package->manifest.paletteCount == 1);
    CHECK(addon.stageLists ==
          std::vector{
              StageList{.providedEntry = 0,
                        .stages = {ListedStage{
                            .source = "base", .level = "G1", .entries = {walkersOfTheSample()}}}}});
}

TEST_CASE("a folder and the same package in the store are read into the same form",
          "[game][addons][play]") {
    test::HostileFolderBuilder project("playable-addon-project");
    test::FolderRecipeFactory::create("evening-walk-folder", project);
    game::GameIntakeFacade game(kGameVersion);
    const EscapedText told = FileNameTextAdapter::fromBytes("walk");
    FindingListBuilder findings(told);
    const FolderPackResult packed = game.checkFolder(project.path(), told, findings);
    REQUIRE(packed.accepted != nullptr);
    const PlayableAddon ofTheFolder = addonOf(readingOf(packed.image, AddonOrigin::Folder));

    StoredAddon stored(packed.image);
    const StoredPackageProof proof = stored.readFrom(packed.image);
    REQUIRE(proof.refusal == std::nullopt);
    CHECK(proof.proven.has_value());
    const PlayableAddon ofTheStore = addonOf(stored.reading());

    CHECK(ofTheFolder.stageLists == ofTheStore.stageLists);
    CHECK(entriesOf(ofTheStore) == 1);
    CHECK((ofTheFolder.package->manifest == ofTheStore.package->manifest));
    CHECK(ofTheFolder.id == ofTheStore.id);
    CHECK(ofTheFolder.addon == ofTheStore.addon);
    CHECK(ofTheFolder.origin == AddonOrigin::Folder);
    CHECK(ofTheStore.origin == AddonOrigin::File);
}

TEST_CASE("a stored package of which one byte has changed is corrupt and gives no lists",
          "[game][addons][play]") {
    const Bytes sound = walk();
    const Bytes changed =
        walkWith(SampleTextFlyweight::kWalk,
                 SampleTextFlyweight::changed(SampleTextFlyweight::kStages, "120", "121"));
    REQUIRE(changed.size() == sound.size());
    StoredAddon stored(sound);
    const StoredPackageProof proof = stored.readFrom(changed);
    CHECK_FALSE(proof.proven.has_value());
    CHECK((proof.refusal == PackageRefusal{.code = AddonCode::PackageCorrupt}));
    CHECK(refusalOf(stored.reading()).code == AddonCode::FileIdentity);
}

TEST_CASE("a file of sixteen mebibytes is read and one byte more is too large",
          "[game][addons][play]") {
    const Bytes package = walk();
    CHECK(PlayableAddonBuilder::kMostFileBytes == 16'777'216);
    const auto refusalAt = [&](usize fileBytes) {
        const Bytes trailing(fileBytes - package.size(), 0);
        return refusalOf(
            readingOf(HostilePackageBuilder()
                          .part(SampleTextFlyweight::kManifestName, SampleTextFlyweight::kWalk)
                          .part(SampleTextFlyweight::kStagesName, SampleTextFlyweight::kStages)
                          .trailingAfterBodies(trailing)
                          .build()
                          .bytes));
    };
    CHECK(refusalAt(16'777'216).code == AddonCode::ContainerTrailing);
    const PackageRefusal tooLarge = refusalAt(16'777'217);
    CHECK(tooLarge.code == AddonCode::FileTooLarge);
    CHECK(tooLarge.values.at(0) == RefusalValue::ofInteger(16'777'217));
    CHECK(tooLarge.values.at(1) == RefusalValue::ofInteger(16'777'216));
}

TEST_CASE("the lists of a package stand in the order in which it provides them",
          "[game][addons][play]") {
    const std::string one = stagesPlacing(1, 1);
    const std::string two = stagesPlacing(2, 1);
    const std::string three = stagesPlacing(3, 1);
    const PlayableAddon addon =
        addonOf(readingOf(packageListing({"b", "c", "a"}, {{"a", one}, {"b", two}, {"c", three}})));
    REQUIRE(addon.stageLists.size() == 3);
    CHECK(addon.stageLists.at(0).providedEntry == 0);
    CHECK(addon.stageLists.at(0).stages.size() == 2);
    CHECK(addon.stageLists.at(1).providedEntry == 1);
    CHECK(addon.stageLists.at(1).stages.size() == 3);
    CHECK(addon.stageLists.at(2).providedEntry == 2);
    CHECK(addon.stageLists.at(2).stages.size() == 1);
}

TEST_CASE("a package with a list that cannot be read gives none of its lists",
          "[game][addons][play]") {
    const std::string sound = stagesPlacing(1, 1);
    const std::string unsound = SampleTextFlyweight::changed(sound, "[0,0,0]", "[0,0]");
    const PackageRefusal refusal =
        refusalOf(readingOf(packageListing({"a", "b"}, {{"a", sound}, {"b", unsound}})));
    CHECK(refusal.part == "shared/b.json");
}

TEST_CASE("a package with a room preset alone is not read again", "[game][addons][play]") {
    const MountedAddon mounted = mountedFrom(presetAlone());
    CHECK_FALSE(PlayableAddonBuilder::needsReading(*mounted.package));
    const std::optional<PlayableAddon> addon = PlayableAddonBuilder::buildUnread(mounted);
    REQUIRE(addon.has_value());
    CHECK(addon.value().id == mounted.id);
    CHECK(addon.value().addon == kAddon);
    CHECK(addon.value().origin == AddonOrigin::Room);
    CHECK(addon.value().package == mounted.package);
    CHECK(addon.value().stageLists.empty());
}

TEST_CASE("a package with a stage list is only taken after it was read", "[game][addons][play]") {
    const std::string withAPreset = SampleTextFlyweight::changed(
        SampleTextFlyweight::kWalk, R"("provides":[)",
        R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":true},)");
    for (const Bytes& package : {walk(), walkWith(withAPreset, SampleTextFlyweight::kStages)}) {
        const MountedAddon mounted = mountedFrom(package);
        CHECK(PlayableAddonBuilder::needsReading(*mounted.package));
        CHECK_FALSE(PlayableAddonBuilder::buildUnread(mounted).has_value());
        CHECK(entriesOf(addonOf(readingOf(package))) == 1);
    }
}

TEST_CASE("only a package of the shared class is read", "[game][addons][play]") {
    MountedAddon mounted = mountedFrom(walk());
    AcceptedPackage ofThePlayerAlone = *mounted.package;
    ofThePlayerAlone.facts.packageClass = PackageClass::Local;
    mounted.package = std::make_shared<const AcceptedPackage>(std::move(ofThePlayerAlone));
    CHECK_FALSE(PlayableAddonBuilder::needsReading(*mounted.package));
    CHECK_FALSE(PlayableAddonBuilder::buildUnread(mounted).has_value());
}

TEST_CASE("the entries of all lists of an add-on count against its share of the memory",
          "[game][addons][play]") {
    const Bytes package =
        packageListing({"a", "b"}, {{"a", stagesPlacing(2, 3)}, {"b", stagesPlacing(1, 4)}});
    constexpr u64 kNeeded = 10 * sizeof(StageListEntry);
    CHECK(entriesOf(addonOf(readingWithin(package, kNeeded))) == 10);
    CHECK((refusalOf(readingWithin(package, kNeeded - 1)) ==
           PackageRefusal{
               .code = AddonCode::IntakeMemory,
               .stage = IntakeStage::S5,
               .values = {RefusalValue::ofWord(AddonWord::S5), RefusalValue::ofInteger(kNeeded)}}));
}

TEST_CASE("an add-on whose lists need too much memory is stopped alone", "[game][addons][play]") {
    constexpr usize kEntriesOfAList = kMostStagesOfAList * kMostEntriesOfAStage;
    constexpr usize kListsThatFit =
        ArrivalLimits::kMostTypedEntryBytes / sizeof(StageListEntry) / kEntriesOfAList;
    const Bytes large = packageOfFullLists(kListsThatFit + 1);
    REQUIRE(large.size() <= PlayableAddonBuilder::kMostFileBytes);
    const PackageRefusal refusal = refusalOf(readingOf(large));
    CHECK(refusal.code == AddonCode::IntakeMemory);
    CHECK(refusal.values.at(1) ==
          RefusalValue::ofInteger((kListsThatFit + 1) * kEntriesOfAList * sizeof(StageListEntry)));
    CHECK(entriesOf(addonOf(readingOf(walk()))) == 1);
}
