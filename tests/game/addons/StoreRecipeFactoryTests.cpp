#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/Paths.h"

#include "FileRecipeFactory.h"
#include "StoreRecipeFactory.h"
#include "game/addons/AddonStoreProxy.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/FindingLineBuilder.h"
#include "game/addons/StoreFindingAdapter.h"

namespace {

using namespace gdl;
using Json = nlohmann::json;
using test::StoreRecipe;
using test::StoreRecipeFactory;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr VersionNumbers kGame{1, 2, 0};
constexpr std::string_view kNothing;
constexpr std::string_view kWalkFile = "evening-walk-a107acd483bcb190.gwad";
constexpr u64 kSecondsInADay = 86'400;

struct RecipeClaim {
    std::string_view input;
    std::string_view looked;
    std::string_view opened;
    std::string_view proved;
};

constexpr std::array kClaims{
    RecipeClaim{"empty-store", "sound entries=0 untaken=0", kNothing, kNothing},
    RecipeClaim{"empty-store-on-a-full-drive", "sound entries=0 untaken=0", kNothing, kNothing},
    RecipeClaim{"empty-store-whose-new-copy-is-exchanged", "sound entries=0 untaken=0", kNothing,
                kNothing},
    RecipeClaim{"empty-store-with-a-broken-entry", "damaged entries=0 untaken=0 store.damaged",
                "-:0:0 note store.repaired dropped=1", kNothing},
    RecipeClaim{"empty-store-with-another-file-at-the-name-of-evening-walk",
                "sound entries=0 untaken=1", kNothing, kNothing},
    RecipeClaim{"installation-beside-a-folder-of-letters", "none entries=0 untaken=0", kNothing,
                kNothing},
    RecipeClaim{"installation-under-a-path-that-is-too-long",
                "unreadable entries=0 untaken=0 unwritable store.path-too-long",
                "-:0:0 error store.path-too-long", kNothing},
    RecipeClaim{"installation-with-a-folder-of-data", "none entries=0 untaken=0", kNothing,
                kNothing},
    RecipeClaim{"no-store", "none entries=0 untaken=0", kNothing, kNothing},
    RecipeClaim{"store-of-a-later-schema", "newer entries=0 untaken=0 store.newer",
                "-:0:0 error store.newer", kNothing},
    RecipeClaim{"store-of-two-installed-one-received-and-one-unknown-file",
                "sound entries=3 untaken=1", kNothing, "sound,sound,sound"},
    RecipeClaim{"store-with-a-broken-entry", "damaged entries=1 untaken=0 store.damaged",
                "-:0:0 note store.repaired dropped=1", "sound"},
    RecipeClaim{"store-with-a-problem-in-each-entry", "sound entries=3 untaken=0", kNothing,
                "package.corrupt,sound,sound"},
    RecipeClaim{"store-with-both-versions-of-evening-walk", "sound entries=2 untaken=0", kNothing,
                "sound,sound"},
    RecipeClaim{"store-with-evening-walk", "sound entries=1 untaken=0", kNothing, "sound"},
    RecipeClaim{"store-with-evening-walk-and-a-file-at-the-target", "sound entries=1 untaken=0",
                kNothing, "sound"},
    RecipeClaim{"store-with-evening-walk-and-a-link-for-its-packages",
                "unreadable entries=0 untaken=0 unwritable store.link", "-:0:0 error store.link",
                kNothing},
    RecipeClaim{"store-with-evening-walk-and-a-target-that-cannot-be-written",
                "sound entries=1 untaken=0", kNothing, "sound"},
    RecipeClaim{"store-with-evening-walk-and-an-exchanged-lock", "sound entries=1 untaken=0",
                "-:0:0 error store.lock-moved", "sound"},
    RecipeClaim{"store-with-evening-walk-and-an-index-elsewhere",
                "not-local entries=0 untaken=0 store.index-not-local",
                "-:0:0 error store.index-not-local", kNothing},
    RecipeClaim{"store-with-evening-walk-and-an-unreadable-index",
                "unreadable entries=0 untaken=0 store.index-unreadable",
                "-:0:0 error store.index-unreadable os=any", kNothing},
    RecipeClaim{"store-with-evening-walk-and-an-unwritable-lock",
                "sound entries=1 untaken=0 unwritable", "-:0:0 error store.unwritable os=any",
                "sound"},
    RecipeClaim{"store-with-evening-walk-and-no-locks", "sound entries=1 untaken=0",
                "-:0:0 error store.no-lock os=any", "sound"},
    RecipeClaim{"store-with-evening-walk-as-a-link", "sound entries=1 untaken=0", kNothing,
                "package.not-regular"},
    RecipeClaim{"store-with-evening-walk-changing-as-it-is-read", "sound entries=1 untaken=0",
                kNothing, "package.changed"},
    RecipeClaim{"store-with-evening-walk-damaged", "sound entries=1 untaken=0", kNothing,
                "package.corrupt"},
    RecipeClaim{"store-with-evening-walk-elsewhere", "sound entries=1 untaken=0", kNothing,
                "package.not-local"},
    RecipeClaim{"store-with-evening-walk-held-by-another-program", "sound entries=1 untaken=0",
                kNothing, "sound"},
    RecipeClaim{"store-with-evening-walk-of-an-earlier-draft", "sound entries=1 untaken=0",
                kNothing, "api.draft"},
    RecipeClaim{"store-with-evening-walk-on", "sound entries=1 untaken=0", kNothing, "sound"},
    RecipeClaim{"store-with-evening-walk-on-held-by-a-game", "sound entries=1 untaken=0 held",
                "-:0:0 error store.busy", "sound"},
    RecipeClaim{"store-with-evening-walk-that-cannot-be-listed", "sound entries=1 untaken=0",
                kNothing, "sound"},
    RecipeClaim{"store-with-evening-walk-unreadable", "sound entries=1 untaken=0", kNothing,
                "package.unreadable"},
    RecipeClaim{"store-with-evening-walk-unreadable-and-no-index",
                "damaged entries=0 untaken=0 store.damaged", "-:0:0 error store.incomplete",
                kNothing},
    RecipeClaim{"store-with-evening-walk-without-its-folder", "sound entries=1 untaken=0", kNothing,
                "package.missing"},
    RecipeClaim{"store-with-lantern-room-on-and-quiet-room", "sound entries=2 untaken=0", kNothing,
                "sound,sound"},
    RecipeClaim{"store-with-lantern-room-received", "sound entries=1 untaken=0", kNothing,
                "sound"}};
constexpr std::string_view kFullStore = "store-with-256-entries";
constexpr std::string_view kStoreUnderALongPath = "installation-under-a-path-that-is-too-long";

std::string_view wordOf(StoreCondition condition) {
    switch (condition) {
    case StoreCondition::None: return "none";
    case StoreCondition::Sound: return "sound";
    case StoreCondition::Damaged: return "damaged";
    case StoreCondition::Newer: return "newer";
    case StoreCondition::Unreadable: return "unreadable";
    case StoreCondition::NotLocal: return "not-local";
    }
    return "unknown";
}

std::string spellingOf(AddonCode code) {
    return std::string(AddonCodeFlyweight::row(code).spelling);
}

game::AddonStoreProxy storeOf(const StoreRecipe& recipe) {
    return {recipe.services, std::string(kGameVersion), recipe.installation};
}

StoreView viewOf(const StoreRecipe& recipe) {
    const auto view = storeOf(recipe).look({});
    REQUIRE(view.has_value());
    return *view;
}

std::string toldOf(const StoreView& view) {
    return std::format("{} entries={} untaken={}{}{}{}", wordOf(view.condition),
                       view.index.entries.size(), view.untaken, view.lockHeld ? " held" : "",
                       view.writable ? "" : " unwritable",
                       view.code ? " " + spellingOf(*view.code) : "");
}

std::string withAnySystemNumber(std::string line) {
    constexpr std::string_view kNumber = " os=";
    if (const usize at = line.find(kNumber); at != std::string::npos) {
        line.replace(at + kNumber.size(), std::string::npos, "any\n");
    }
    return line;
}

std::string linesOf(const StoreOpening& opening) {
    std::string lines;
    for (const Finding& finding : game::StoreFindingAdapter(kGame).ofOpening(opening)) {
        lines += withAnySystemNumber(game::FindingLineBuilder::build(finding));
    }
    return lines;
}

std::string linesOf(std::string_view claimed) {
    return claimed.empty() ? std::string() : std::string(claimed) + "\n";
}

std::string proofsOf(const StoreRecipe& recipe) {
    const StoreMeans means = storeOf(recipe).means();
    const StoredPackageRuleChain chain(
        StoreFolderFacade(means.fileSystem, recipe.installation / kStoreRootName), means.judge,
        means.retries());
    std::string proofs;
    for (const StoreEntry& entry : viewOf(recipe).index.entries) {
        const StoredPackageProof proof = chain.prove(entry, IntakeDepth::Full);
        proofs += (proofs.empty() ? "" : ",") +
                  (proof.refusal ? spellingOf(proof.refusal->code) : std::string("sound"));
    }
    return proofs;
}

std::vector<StoreEntry> entriesOf(std::string_view input) {
    const test::HostileFolderBuilder root("store-recipe");
    return viewOf(StoreRecipeFactory::create(input, root.path())).index.entries;
}

} // namespace

TEST_CASE("each store of a golden command line is looked at, opened and proven as it is claimed",
          "[game][addons][store]") {
    for (const RecipeClaim& claim : kClaims) {
        CAPTURE(claim.input);
        const test::HostileFolderBuilder root("store-recipe");
        const StoreRecipe recipe = StoreRecipeFactory::create(claim.input, root.path());
        CHECK(recipe.arisesOnThisSystem == (claim.input != kStoreUnderALongPath ||
                                            kSystemPathMeasure == PathMeasure::WholePath));
        if (!recipe.arisesOnThisSystem) {
            continue;
        }
        const test::FolderSnapshot before = test::FolderSnapshotBuilder::build(root.path());
        CHECK(toldOf(viewOf(recipe)) == claim.looked);
        CHECK(proofsOf(recipe) == claim.proved);
        CHECK(test::FolderSnapshotBuilder::build(root.path()) == before);
        CHECK(linesOf(storeOf(recipe).openForWriting({})) == linesOf(claim.opened));
    }
}

TEST_CASE("every store of a golden command line has a claim", "[game][addons][store]") {
    std::vector<std::string_view> claimed{kFullStore};
    for (const RecipeClaim& claim : kClaims) {
        claimed.push_back(claim.input);
    }
    std::ranges::sort(claimed);
    CHECK(StoreRecipeFactory::inputs() == claimed);
    const test::HostileFolderBuilder root("store-recipe");
    CHECK_THROWS_AS(StoreRecipeFactory::create("no-such-store", root.path()),
                    std::invalid_argument);
}

TEST_CASE("the packages of the golden command lines lie beside every store",
          "[game][addons][store]") {
    const test::HostileFolderBuilder root("store-recipe");
    const StoreRecipe recipe = StoreRecipeFactory::create("no-store", root.path());
    CHECK(recipe.installation == root.path());
    CHECK(viewOf(recipe).condition == StoreCondition::None);
    const std::map<std::string, std::string> packages{
        {"evening-walk.gwad", "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d"},
        {"evening-walk-2.gwad", "55664237cfefb2ca440745aa390757a2b8ad2b39619469a14074b49189dd2aa2"},
        {"lantern-room.gwad", "8276b6fb3ffed2658ee5f919564c9727531058c83cdee494ff5ae734a15c260d"},
        {"quiet-room.gwad", "b9df2a471702c08085f2dac7ca661f9103aecfa8791dbf90a40bab264040951c"}};
    for (const auto& [name, id] : packages) {
        CAPTURE(name);
        const auto bytes = readFile(root.path() / name);
        CHECK(test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(bytes).build().id) ==
              id);
    }
    CHECK(std::filesystem::exists(root.path() / "api-newer.gwad"));
    CHECK(std::filesystem::exists(root.path() / "definition-palette.gwad"));
    CHECK_FALSE(std::filesystem::exists(root.path() / "addons"));
    CHECK_FALSE(std::filesystem::exists(root.path() / "not-there.gwad"));
}

TEST_CASE("the store of three add-ons is the one that the golden list tells",
          "[game][addons][store]") {
    const Json goldens = Json::parse(
        readTextFile(std::filesystem::path(GDL_TEST_ADDON_VECTOR_DIR) / "verb-reports.json"));
    const auto golden =
        std::ranges::find(goldens.at("cases"), "list-of-three",
                          [](const Json& one) { return one.at("name").get<std::string>(); });
    REQUIRE(golden != goldens.at("cases").end());
    const Json& told = golden->at("report").at("data");

    const test::HostileFolderBuilder root("store-recipe");
    const StoreRecipe recipe =
        StoreRecipeFactory::create(golden->at("input").get<std::string>(), root.path());
    const StoreView view = viewOf(recipe);
    CHECK(view.untaken == told.at("store").at("untaken").get<usize>());
    REQUIRE(view.index.entries.size() == told.at("entries").size());
    u64 bytes = 0;
    for (usize place = 0; place < view.index.entries.size(); ++place) {
        const StoreEntry& entry = view.index.entries.at(place);
        const Json& listed = told.at("entries").at(place);
        CAPTURE(listed.at("addon").get<std::string>());
        CHECK(packageIdText(entry.id) == listed.at("package").get<std::string>());
        CHECK(entry.addon.text() == listed.at("addon").get<std::string>());
        CHECK(entry.labels.title == listed.at("title").get<std::string>());
        CHECK(entry.labels.author == listed.value("author", ""));
        CHECK(entry.labels.summary == listed.value("summary", ""));
        CHECK(entry.labels.license == listed.value("license", ""));
        CHECK(entry.fileBytes == listed.at("bytes").get<u64>());
        CHECK(entry.enabled == listed.at("enabled").get<bool>());
        const std::string state = listed.at("state").get<std::string>();
        CHECK(kStoredStateWords.at(static_cast<usize>(entry.state)) == state);
        CHECK(entry.addedDay * kSecondsInADay == listed.at("receivedAt").get<u64>());
        CHECK(entry.usedDay * kSecondsInADay == listed.at("usedAt").get<u64>());
        const std::string_view folder = state == "installed" ? "packages" : "received";
        CHECK(std::filesystem::file_size(root.path() / kStoreRootName / folder /
                                         listed.at("file").get<std::string>()) == entry.fileBytes);
        bytes += entry.fileBytes;
    }
    CHECK(told.at("store").at("bytes").get<u64>() == bytes);
}

TEST_CASE("the entries of the stores have the states that their names tell",
          "[game][addons][store]") {
    CHECK_FALSE(entriesOf("store-with-evening-walk").at(0).enabled);
    CHECK(entriesOf("store-with-evening-walk-on").at(0).enabled);
    CHECK(entriesOf("store-with-evening-walk-on-held-by-a-game").at(0).enabled);
    CHECK(entriesOf("store-with-lantern-room-received").at(0).state == StoredState::Received);

    const auto versions = entriesOf("store-with-both-versions-of-evening-walk");
    CHECK(versions.at(0).addon == versions.at(1).addon);
    CHECK(versions.at(0).labels.version == VersionNumbers{1, 0, 0});
    CHECK(versions.at(1).labels.version == VersionNumbers{1, 1, 0});
    CHECK(versions.at(0).enabled);
    CHECK_FALSE(versions.at(1).enabled);

    const auto rooms = entriesOf("store-with-lantern-room-on-and-quiet-room");
    CHECK(rooms.at(0).addon.text() == "lantern-room");
    CHECK(rooms.at(0).enabled);
    CHECK(rooms.at(1).addon.text() == "quiet-room");
    CHECK_FALSE(rooms.at(1).enabled);

    const auto problems = entriesOf("store-with-a-problem-in-each-entry");
    CHECK(problems.at(0).problem == "package.corrupt");
    CHECK(problems.at(0).lastRun == "package.corrupt");
    CHECK(problems.at(0).enabled);
    CHECK(problems.at(1).adopted);
    CHECK(problems.at(1).enabled);
    CHECK(problems.at(1).state == StoredState::Received);
    CHECK_FALSE(problems.at(2).enabled);
}

TEST_CASE("the full store holds as many add-ons as a store takes", "[game][addons][store]") {
    const test::HostileFolderBuilder root("store-recipe");
    const StoreRecipe recipe = StoreRecipeFactory::create(kFullStore, root.path());
    CHECK(recipe.arisesOnThisSystem);
    REQUIRE(viewOf(recipe).index.entries.size() == StoreLimits::kMostEntries);
    CHECK(toldOf(viewOf(recipe)) == "sound entries=256 untaken=0");
    std::set<StoredState> states;
    for (const StoreEntry& entry : viewOf(recipe).index.entries) {
        states.insert(entry.state);
    }
    CHECK(states.size() == 2);
}

TEST_CASE("a folder of somebody else is refused as a store", "[game][addons][store]") {
    for (const auto& [input, folder, code] :
         std::array<std::tuple<std::string_view, std::string_view, AddonCode>, 2>{
             {{"installation-with-a-folder-of-data", "data", AddonCode::StoreRootRefused},
              {"installation-beside-a-folder-of-letters", "letters", AddonCode::StoreNotAStore}}}) {
        CAPTURE(input);
        const test::HostileFolderBuilder root("store-recipe");
        const StoreRecipe recipe = StoreRecipeFactory::create(input, root.path());
        game::AddonVerbRequest request;
        request.store = paths::genericUtf8(root.path() / folder);
        const auto looked = storeOf(recipe).look(request);
        REQUIRE_FALSE(looked.has_value());
        CHECK(looked.error().code == code);
    }
}

TEST_CASE("a store that another handle holds opens once the handle is gone",
          "[game][addons][store]") {
    const test::HostileFolderBuilder root("store-recipe");
    StoreRecipe recipe =
        StoreRecipeFactory::create("store-with-evening-walk-on-held-by-a-game", root.path());
    REQUIRE(recipe.heldLock.has_value());
    recipe.heldLock.reset();
    CHECK(storeOf(recipe).openForWriting({}).mode == StoreMode::Writer);
}

TEST_CASE("the disturbed stores refuse the one call that their names tell",
          "[game][addons][store]") {
    const test::HostileFolderBuilder full("store-recipe");
    const auto drive = StoreRecipeFactory::create("empty-store-on-a-full-drive", full.path());
    CHECK(drive.services.fileSystem->freeBytes(full.path() / kStoreRootName) == u64{1'048'576});

    const test::HostileFolderBuilder unwritable("store-recipe/unwritable");
    const auto target = StoreRecipeFactory::create(
        "store-with-evening-walk-and-a-target-that-cannot-be-written", unwritable.path());
    StoreFileSystem& targets = *target.services.fileSystem;
    CHECK(targets.create(unwritable.path() / "copy.gwad.part").file == nullptr);
    CHECK(targets.create(unwritable.path() / "other.gwad.part").file != nullptr);

    const test::HostileFolderBuilder held("store-recipe/held");
    const auto package =
        StoreRecipeFactory::create("store-with-evening-walk-held-by-another-program", held.path());
    const auto walk = held.path() / kStoreRootName / "packages" / kWalkFile;
    CHECK(package.services.fileSystem->remove(walk).outcome == FileChangeOutcome::Refused);
    CHECK(std::filesystem::exists(walk));

    const test::HostileFolderBuilder taken("store-recipe/taken");
    StoreRecipeFactory::create("store-with-evening-walk-and-a-file-at-the-target", taken.path());
    CHECK(readTextFile(taken.path() / "copy.gwad") == "note");
}

TEST_CASE("the judges of the stores answer as their names tell", "[game][addons][store]") {
    const auto walk = test::FileRecipeFactory::create("evening-walk-package").bytes.value();
    const auto judgedBy = [&](const StoreRecipe& recipe) {
        PackageMemoryAdapter source(walk);
        return recipe.services.judge(source, IntakeDepth::Full,
                                     {.bytes = test::PlainIdentityBuilder(walk).build().id});
    };
    const test::HostileFolderBuilder exchanged("store-recipe");
    const JudgedPackage other = judgedBy(
        StoreRecipeFactory::create("empty-store-whose-new-copy-is-exchanged", exchanged.path()));
    REQUIRE(other.result.refusal.has_value());
    CHECK(other.result.refusal->code == AddonCode::FileIdentity);

    const test::HostileFolderBuilder unlisted("store-recipe/unlisted");
    const auto endless = StoreRecipeFactory::create("store-with-evening-walk-that-cannot-be-listed",
                                                    unlisted.path());
    CHECK(endless.services.clock->today() > StoreLimits::kLatestDay);
    const JudgedPackage judged = judgedBy(endless);
    REQUIRE(judged.labels.has_value());
    StoreEntry entry = viewOf(endless).index.entries.at(0);
    CHECK(entry.keepsItsLimits());
    entry.labels = *judged.labels;
    CHECK_FALSE(entry.keepsItsLimits());
}
