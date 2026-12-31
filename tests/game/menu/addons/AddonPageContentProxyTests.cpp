#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/MountPlanBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/PackageMountBuilder.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/StoredNameAdapter.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageContentProxy.h"

using namespace gdl;
using gdl::game::AddonPageContent;
using gdl::game::AddonPageContentProxy;
using gdl::game::AddonPageLine;
using gdl::game::AddonPageSaves;

namespace {

using ListPointer = std::shared_ptr<const MountedAddonList>;

MountedAddonList listOf(const std::vector<std::string>& addons) {
    MountedAddonList list{.mode = StoreMode::Writer, .settled = true, .rows = {}};
    for (const std::string& addon : addons) {
        list.rows.push_back(
            {.id = {}, .addon = addon, .kinds = {}, .state = AddonRowState::Mounted});
    }
    return list;
}

ListPointer handedOut(const std::vector<std::string>& addons) {
    return std::make_shared<const MountedAddonList>(listOf(addons));
}

AddonPageContent pageOf(const std::vector<std::string>& addons) {
    AddonPageContent content;
    for (const std::string& addon : addons) {
        content.rows.push_back({.addon = addon,
                                .state = AddonRowState::Mounted,
                                .kinds = {},
                                .saves = AddonPageSaves::AsUsual});
    }
    return content;
}

AddonPageContent pageWithoutAddons() {
    return {.lines = {{.line = AddonPageLine::NoneOn}}, .rows = {}};
}

std::shared_ptr<const MountedAddon> mountedAs(std::string_view addon, const PackageId& id) {
    return std::make_shared<const MountedAddon>(
        MountedAddon{.id = id,
                     .addon = std::string(addon),
                     .origin = AddonOrigin::File,
                     .package = std::make_shared<const AcceptedPackage>(),
                     .settingValues = {},
                     .parts = nullptr});
}

} // namespace

TEST_CASE("the first look at a run's add-ons always brings something to show",
          "[game][menu][addon-page]") {
    const ListPointer list = handedOut({"night-watch"});
    AddonPageContentProxy withAList([&list] { return ListPointer{list}; });
    CHECK(withAList.refresh());
    CHECK(withAList.content() == pageOf({"night-watch"}));

    AddonPageContentProxy withoutAList([] { return ListPointer{}; });
    CHECK(withoutAList.refresh());
    CHECK(withoutAList.content() == pageWithoutAddons());
    CHECK_FALSE(withoutAList.refresh());
}

TEST_CASE("a page that nobody answers shows a run without add-ons", "[game][menu][addon-page]") {
    AddonPageContentProxy page(AddonPageContentProxy::Source{});
    CHECK(page.refresh());
    CHECK(page.content() == pageWithoutAddons());
    CHECK_FALSE(page.refresh());
}

TEST_CASE("a list is asked for once at each look and read once in all",
          "[game][menu][addon-page]") {
    const auto list = std::make_shared<MountedAddonList>(listOf({"night-watch"}));
    int asked = 0;
    AddonPageContentProxy page([&list, &asked] {
        ++asked;
        return ListPointer{list};
    });
    REQUIRE(page.refresh());
    CHECK(asked == 1);

    list->rows.at(0).addon = "sand-storm";
    CHECK_FALSE(page.refresh());
    CHECK(asked == 2);
    CHECK(page.content() == pageOf({"night-watch"}));
}

TEST_CASE("another list with equal rows changes nothing, and what changes after it is seen",
          "[game][menu][addon-page]") {
    ListPointer list = handedOut({"night-watch"});
    AddonPageContentProxy page([&list] { return list; });
    REQUIRE(page.refresh());

    const auto equal = std::make_shared<MountedAddonList>(listOf({"night-watch"}));
    list = equal;
    CHECK_FALSE(page.refresh());
    equal->rows.at(0).addon = "calm-room";
    CHECK_FALSE(page.refresh());
    CHECK(page.content() == pageOf({"night-watch"}));

    list = handedOut({"night-watch", "sand-storm"});
    CHECK(page.refresh());
    CHECK(page.content() == pageOf({"night-watch", "sand-storm"}));
}

TEST_CASE("an add-on that stops while the page is open shows its new state and the reason",
          "[game][menu][addon-page]") {
    PackageId id;
    id.bytes.front() = 1;
    StoreEntry entry(id, StoredAddonId::fromText("night-watch").value());
    entry.enabled = true;
    entry.state = StoredState::Installed;
    std::vector<StoreEntry> entries{std::move(entry)};
    RunOutcomeBuilder run;
    run.takeMode(StoreMode::Writer);
    run.takePlan(MountPlanBuilder::build(entries, {}), entries);
    run.takeMount(
        PackageMount{.entry = entries.at(0), .mounted = mountedAs("night-watch", entries.at(0).id)},
        entries.at(0));
    AddonPageContentProxy page([&run] { return run.list(); });
    REQUIRE(page.refresh());
    REQUIRE(page.content().rows.at(0).state == AddonRowState::Mounted);
    REQUIRE(page.content().notLoaded == 0);

    run.takeStop(entries.at(0).id, AddonCode::PackageChanged, entries);
    CHECK(page.refresh());
    CHECK(page.content().rows.at(0).state == AddonRowState::Stopped);
    CHECK(page.content().rows.at(0).code == "package.changed");
    CHECK(page.content().notLoaded == 1);
    CHECK_FALSE(page.refresh());
}

TEST_CASE("a list and the add-ons in it are let go as soon as they are read",
          "[game][menu][addon-page]") {
    std::shared_ptr<const MountedAddon> mounted = mountedAs("night-watch", {});
    MountedAddonList rows = listOf({"night-watch"});
    rows.rows.at(0).mounted = mounted;
    ListPointer list = std::make_shared<const MountedAddonList>(std::move(rows));
    const std::weak_ptr<const MountedAddon> openPackage = mounted;
    const std::weak_ptr<const MountedAddonList> read = list;
    AddonPageContentProxy page([&list] { return list; });
    REQUIRE(page.refresh());
    CHECK(list.use_count() == 1);
    CHECK_FALSE(page.refresh());
    CHECK(list.use_count() == 1);

    mounted.reset();
    REQUIRE_FALSE(openPackage.expired());
    list.reset();
    CHECK(read.expired());
    CHECK(openPackage.expired());
    CHECK(page.content() == pageOf({"night-watch"}));
}

TEST_CASE("a list that lies where an earlier one lay is taken as new", "[game][menu][addon-page]") {
    MountedAddonList place = listOf({"night-watch"});
    ListPointer list(std::make_shared<int>(1), &place);
    AddonPageContentProxy page([&list] { return list; });
    REQUIRE(page.refresh());

    list.reset();
    place = listOf({"sand-storm"});
    list = ListPointer(std::make_shared<int>(2), &place);
    CHECK(page.refresh());
    CHECK(page.content() == pageOf({"sand-storm"}));
}

TEST_CASE("a list made after the earlier one was freed is taken as new",
          "[game][menu][addon-page]") {
    ListPointer list = handedOut({"night-watch"});
    AddonPageContentProxy page([&list] { return list; });
    REQUIRE(page.refresh());

    list.reset();
    list = handedOut({"sand-storm"});
    CHECK(page.refresh());
    CHECK(page.content() == pageOf({"sand-storm"}));
}

TEST_CASE("the rows go when a run has no list any more", "[game][menu][addon-page]") {
    ListPointer list = handedOut({"night-watch"});
    AddonPageContentProxy page([&list] { return list; });
    REQUIRE(page.refresh());

    list.reset();
    CHECK(page.refresh());
    CHECK(page.content() == pageWithoutAddons());
    CHECK_FALSE(page.refresh());
}

TEST_CASE("a look that fails leaves what stands, and the next one goes on",
          "[game][menu][addon-page]") {
    ListPointer list = handedOut({"night-watch"});
    bool fails = true;
    AddonPageContentProxy page([&list, &fails] {
        if (fails) {
            throw std::runtime_error("no list");
        }
        return list;
    });
    CHECK_THROWS_AS(page.refresh(), std::runtime_error);
    fails = false;
    CHECK(page.refresh());

    fails = true;
    list = handedOut({"sand-storm"});
    CHECK_THROWS_AS(page.refresh(), std::runtime_error);
    CHECK(page.content() == pageOf({"night-watch"}));
    fails = false;
    CHECK(page.refresh());
    CHECK(page.content() == pageOf({"sand-storm"}));
}
