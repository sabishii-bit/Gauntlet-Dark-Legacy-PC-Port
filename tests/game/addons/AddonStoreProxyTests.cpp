#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "StoreRecipeFactory.h"
#include "game/addons/AddonStoreProxy.h"
#include "game/addons/AddonVerbRequest.h"

namespace {

using namespace gdl;
using namespace gdl::game;

constexpr std::string_view kGameVersion = "1.2.5-beta";

AddonVerbRequest askingFor(const std::filesystem::path& store) {
    AddonVerbRequest request;
    request.store = paths::genericUtf8(store);
    return request;
}

AddonStoreProxy storeOf(const test::StoreRecipe& recipe) {
    return {recipe.services, std::string(kGameVersion), recipe.installation};
}

} // namespace

TEST_CASE("a store is the one of the installation unless the command line names a folder",
          "[game][addons][store]") {
    const test::HostileFolderBuilder root("addon-store-proxy");
    CHECK_FALSE(AddonStoreProxy::folderNamedBy({}).has_value());
    const std::filesystem::path elsewhere = root.path() / paths::fromUtf8("Welt\xC3\xA4");
    CHECK(AddonStoreProxy::folderNamedBy(askingFor(elsewhere)) == elsewhere);

    const auto recipe = test::StoreRecipeFactory::create("store-with-evening-walk", root.path());
    const AddonStoreProxy store = storeOf(recipe);
    CHECK(store.installation() == root.path());
    const auto own = store.look({});
    REQUIRE(own.has_value());
    CHECK(own->condition == StoreCondition::Sound);
    CHECK(own->index.entries.size() == 1);
    const test::HostileFolderBuilder otherRoot("addon-store-proxy-elsewhere");
    test::StoreRecipeFactory::create("store-with-both-versions-of-evening-walk", otherRoot.path());
    const AddonVerbRequest otherStore = askingFor(otherRoot.path() / "addons");
    const auto named = store.look(otherStore);
    REQUIRE(named.has_value());
    CHECK(named->index.entries.size() == 2);

    const StoreOpening opening = store.openForWriting({});
    CHECK(opening.mode == StoreMode::Writer);
    REQUIRE(opening.store != nullptr);
    CHECK(opening.store->index().entries.size() == 1);
    const StoreOpening otherOpening = store.openForWriting(otherStore);
    REQUIRE(otherOpening.store != nullptr);
    CHECK(otherOpening.store->index().entries.size() == 2);
}

TEST_CASE("a folder that is no store is refused by a look and by an opening",
          "[game][addons][store]") {
    const test::HostileFolderBuilder root("addon-store-proxy");
    const auto recipe =
        test::StoreRecipeFactory::create("installation-beside-a-folder-of-letters", root.path());
    const AddonStoreProxy store = storeOf(recipe);
    const AddonVerbRequest letters = askingFor(root.path() / "letters");
    const auto looked = store.look(letters);
    REQUIRE_FALSE(looked.has_value());
    CHECK(looked.error().code == AddonCode::StoreNotAStore);
    CHECK(store.openForWriting(letters).code == AddonCode::StoreNotAStore);
}

TEST_CASE("the means of a store are the services, the version of the game and a judge",
          "[game][addons][store]") {
    const test::HostileFolderBuilder root("addon-store-proxy");
    auto recipe = test::StoreRecipeFactory::create("store-with-evening-walk", root.path());
    const StoreMeans means = storeOf(recipe).means();
    CHECK(&means.fileSystem == recipe.services.fileSystem.get());
    CHECK(&means.clock == recipe.services.clock.get());
    CHECK(means.game == VersionNumbers{1, 2, 5});
    CHECK(means.patience == RefusalPatience::TriesAgain);
    CHECK(means.judge);

    usize asked = 0;
    recipe.services.judge = [&](PackageSource&, IntakeDepth, const PackageId&) {
        ++asked;
        return JudgedPackage{};
    };
    recipe.services.patience = RefusalPatience::FinalAtOnce;
    const StoreMeans given = storeOf(recipe).means();
    CHECK(given.patience == RefusalPatience::FinalAtOnce);
    const std::vector<u8> nothing;
    PackageMemoryAdapter source(nothing);
    given.judge(source, IntakeDepth::Full, {});
    CHECK(asked == 1);
}

TEST_CASE("the environment of a store verb shares one clock, one judge and one store",
          "[game][addons][store]") {
    const test::HostileFolderBuilder root("addon-store-proxy");
    const auto recipe = test::StoreRecipeFactory::create("store-with-evening-walk", root.path());
    const AddonStoreEnvironment environment(recipe.services, std::string(kGameVersion),
                                            recipe.installation);
    CHECK(environment.clock == recipe.services.clock);
    CHECK(environment.judge);
    CHECK(environment.store.installation() == recipe.installation);
    const auto view = environment.store.look({});
    REQUIRE(view.has_value());
    CHECK(view->index.entries.size() == 1);

    const AddonStoreServices defaults;
    CHECK(defaults.fileSystem != nullptr);
    CHECK(defaults.clock != nullptr);
    CHECK_FALSE(defaults.judge);
    CHECK(defaults.patience == kSystemRefusalPatience);
}
