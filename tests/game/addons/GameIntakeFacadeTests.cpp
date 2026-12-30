#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/packing/HostileFolderBuilder.h"

#include "FolderRecipeFactory.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/GameIntakeFacade.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/catalog/StageListCheckStrategy.h"

namespace {

using namespace gdl;
using namespace gdl::game;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kFolderPath = "a/walk";

EscapedText folderPath() {
    return FileNameTextAdapter::fromBytes(kFolderPath);
}

} // namespace

TEST_CASE("the tables of the game carry its version, its kinds and its expansions",
          "[game][addons]") {
    GameIntakeFacade game("12.34.56-beta.7");
    const IntakeTables tables = game.tables();
    CHECK(tables.manifest.game == VersionNumbers{12, 34, 56});
    CHECK(tables.manifest.kinds.all().size() == 20);
    CHECK(tables.manifest.expansions.size() == 2);
    CHECK_FALSE(tables.manifest.levels.empty());
    CHECK_THROWS_AS(GameIntakeFacade("1.2"), std::invalid_argument);
}

TEST_CASE("each finding of a folder goes into the list of the verb", "[game][addons]") {
    test::HostileFolderBuilder folder("game-intake");
    test::FolderRecipeFactory::create(
        "evening-walk-folder-with-the-id-evening-and-a-summary-of-161-characters", folder);
    GameIntakeFacade game(kGameVersion);
    FindingListBuilder findings(folderPath());
    const FolderPackResult refused = game.checkFolder(folder.path(), folderPath(), findings);
    CHECK(refused.accepted == nullptr);
    REQUIRE(findings.errors() == 2);
    CHECK(findings.build() == refused.findings);
    CHECK(findings.build().front().path.text() == "a/walk/addon.json");
}

TEST_CASE("the stage lists of the package read last can be asked for", "[game][addons]") {
    test::HostileFolderBuilder folder("game-intake");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    GameIntakeFacade game(kGameVersion);
    CHECK(game.stageLists().listOf(0) == nullptr);
    FindingListBuilder findings(folderPath());
    REQUIRE(game.checkFolder(folder.path(), folderPath(), findings).accepted != nullptr);
    const StageList* list = game.stageLists().listOf(0);
    REQUIRE(list != nullptr);
    REQUIRE(list->stages.size() == 1);
    CHECK(list->stages.front().level == "G1");
    CHECK(game.stageLists().listOf(1) == nullptr);
}

TEST_CASE("the facts of a package are told in the words of the report", "[game][addons]") {
    test::HostileFolderBuilder folder("game-intake");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    GameIntakeFacade game(kGameVersion);
    FindingListBuilder findings(folderPath());
    const FolderPackResult walk = game.checkFolder(folder.path(), folderPath(), findings);
    REQUIRE(walk.accepted != nullptr);
    AcceptedAddon facts = game.factsOf(*walk.accepted, 12);
    CHECK(facts.addon == "evening-walk");
    CHECK(facts.author == "Sample Author");
    CHECK(facts.bytes == 12);
    CHECK(facts.kinds == std::vector<std::string>{"stage-list"});
    CHECK(facts.packageClass == AddonWord::Shared);
    CHECK(facts.saveEffect == AddonWord::Play);
    CHECK(facts.runnable == nullptr);

    walk.accepted->facts.packageClass = PackageClass::Local;
    walk.accepted->facts.saveEffect = SaveEffect::None;
    facts = game.factsOf(*walk.accepted, 12);
    CHECK(facts.packageClass == AddonWord::Local);
    CHECK(facts.saveEffect == AddonWord::None);
    walk.accepted->facts.saveEffect = SaveEffect::More;
    CHECK_THROWS_AS(game.factsOf(*walk.accepted, 12), std::logic_error);
}
