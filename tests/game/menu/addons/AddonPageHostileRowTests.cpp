#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Types.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageLimits.h"
#include "game/menu/addons/AddonPageRowBuilder.h"

using namespace gdl;
using gdl::game::AddonPageContent;
using gdl::game::AddonPageKind;
using gdl::game::AddonPageLimits;
using gdl::game::AddonPageRow;
using gdl::game::AddonPageRowBuilder;
using gdl::game::AddonPageRunLine;

namespace {

using Kinds = std::vector<AddonPageKind>;
using Names = std::vector<std::string>;
using Rows = std::vector<AddonRow>;

constexpr std::string_view kMarkedManifest =
    R"({"format":1,"id":"night-watch","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"markoftitle","author":"markofauthor","summary":"markofsummary",)"
    R"("license":"markoflicense","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}]})";
constexpr std::string_view kMark = "markof";
constexpr std::string_view kIdAlphabet = "abcdefghijklmnopqrstuvwxyz0123456789-";

AddonRow addonRow(std::string_view addon, AddonRowState state = AddonRowState::Pending,
                  std::optional<std::string> code = std::nullopt) {
    return {.id = {},
            .addon = std::string(addon),
            .kinds = {},
            .state = state,
            .code = std::move(code)};
}

AddonPageContent contentOf(Rows rows) {
    const MountedAddonList list{
        .mode = StoreMode::Writer, .settled = true, .rows = std::move(rows)};
    return AddonPageRowBuilder::contentOf(&list);
}

AddonPageRow pageRowOf(AddonRow row) {
    return contentOf(Rows{std::move(row)}).rows.at(0);
}

std::string shownIdOf(std::string_view addon) {
    return pageRowOf(addonRow(addon)).addon;
}

Kinds kindsOf(Names names) {
    AddonRow row = addonRow("night-watch", AddonRowState::LeftOut);
    row.kinds = std::move(names);
    return pageRowOf(std::move(row)).kinds;
}

std::string invented(std::string_view stem, usize number) {
    return std::string(stem) + std::to_string(number);
}

Names textsOf(const AddonPageContent& content) {
    Names texts;
    for (const AddonPageRunLine& line : content.lines) {
        texts.push_back(line.code.value_or(""));
    }
    for (const AddonPageRow& row : content.rows) {
        texts.push_back(row.addon);
        texts.push_back(row.code.value_or(""));
    }
    return texts;
}

} // namespace

TEST_CASE("an id of any allowed length is whole", "[game][menu][addon-page]") {
    for (const usize length :
         {usize{2}, usize{3}, AddonPageLimits::kLongestId, AddonPageLimits::kLongestId + 1}) {
        for (const char letter : kIdAlphabet) {
            const std::string addon = "a" + std::string(length - 1, letter);
            CAPTURE(addon);
            CHECK(shownIdOf(addon) == addon);
        }
    }
    CHECK(shownIdOf(kIdAlphabet.substr(0, AddonPageLimits::kLongestId)) ==
          kIdAlphabet.substr(0, AddonPageLimits::kLongestId));
}

TEST_CASE("two ids that differ in their last character stay two", "[game][menu][addon-page]") {
    const std::string stem(AddonPageLimits::kLongestId - 1, 'm');
    const std::array<std::pair<std::string, std::string>, 2> pairs{
        std::pair{stem + "a", stem + "b"}, std::pair{"night-watch", "night-watch-"}};
    for (const auto& [first, second] : pairs) {
        CAPTURE(first, second);
        const AddonPageContent content = contentOf(Rows{addonRow(first), addonRow(second)});
        REQUIRE(content.rows.size() == 2);
        CHECK(content.rows.at(0).addon == first);
        CHECK(content.rows.at(1).addon == second);
        CHECK_FALSE(content.rows.at(0) == content.rows.at(1));
    }
}

TEST_CASE("an add-on named like a state is only an id", "[game][menu][addon-page]") {
    for (const std::string_view addon : {"stopped", "mounted", "game-update"}) {
        for (const AddonRowState state : {AddonRowState::Pending, AddonRowState::Mounted}) {
            CAPTURE(addon, state);
            const AddonPageRow row = pageRowOf(addonRow(addon, state));
            CHECK(row.addon == addon);
            CHECK(row.state == state);
            CHECK_FALSE(row.needsAttention);
        }
    }
}

TEST_CASE("a kind that this game does not know empties the whole place",
          "[game][menu][addon-page]") {
    REQUIRE(kindsOf({"stage-list"}) == Kinds{AddonPageKind::StageList});
    for (const std::string_view unknown :
         {"night-music", "", "Stage-List", "ROOM-PRESET", "stage-list ", "stage", "addons.title"}) {
        CAPTURE(unknown);
        const std::string name(unknown);
        CHECK(kindsOf({name}).empty());
        CHECK(kindsOf({"stage-list", name}).empty());
        CHECK(kindsOf({name, "stage-list", "room-preset"}).empty());
    }
}

TEST_CASE("sixty-four kinds empty the place", "[game][menu][addon-page]") {
    Names names;
    for (usize number = 0; number < StoreLimits::kMostEntryKinds; ++number) {
        names.push_back(invented("kind-", number));
    }
    REQUIRE(names.size() == 64);
    CHECK(kindsOf(names).empty());
    names.back() = "stage-list";
    CHECK(kindsOf(names).empty());
}

TEST_CASE("the greatest number of add-ons is listed whole", "[game][menu][addon-page]") {
    for (const usize count : {AddonPageLimits::kMostRows, AddonPageLimits::kMostRows + 1}) {
        CAPTURE(count);
        Rows rows;
        Names expected;
        for (usize number = 0; number < count; ++number) {
            expected.push_back(invented("addon-", number));
            rows.push_back(addonRow(expected.back(), AddonRowState::LeftOut));
        }
        const AddonPageContent content = contentOf(std::move(rows));
        Names shown;
        for (const AddonPageRow& row : content.rows) {
            shown.push_back(row.addon);
        }
        CHECK(shown == expected);
        CHECK(content.notLoaded == count);
    }
}

TEST_CASE("nothing that an author wrote reaches the page", "[game][menu][addon-page]") {
    const test::ManifestReading reading = test::BuiltManifestFacade::read(kMarkedManifest);
    REQUIRE_FALSE(reading.refusal.has_value());
    REQUIRE(reading.characters(reading.manifest.title) == "markoftitle");
    REQUIRE(reading.characters(reading.manifest.author) == "markofauthor");
    REQUIRE(reading.characters(reading.manifest.summary) == "markofsummary");
    REQUIRE(reading.characters(reading.manifest.license) == "markoflicense");

    auto package = std::make_shared<AcceptedPackage>();
    package->manifest = reading.manifest;
    AddonRow plain = addonRow("night-watch", AddonRowState::Mounted);
    plain.kinds = {"stage-list"};
    plain.saveEffect = SaveEffect::Play;
    AddonRow marked = plain;
    marked.mounted = std::make_shared<const MountedAddon>(MountedAddon{.id = {},
                                                                       .addon = "markofmount",
                                                                       .origin = AddonOrigin::Room,
                                                                       .package = package,
                                                                       .settingValues = {1},
                                                                       .parts = nullptr});
    const AddonPageContent content = contentOf(Rows{marked});
    CHECK(content == contentOf(Rows{plain}));
    for (const std::string& text : textsOf(content)) {
        CAPTURE(text);
        CHECK_FALSE(text.contains(kMark));
    }
}

TEST_CASE("an edited index cannot show a code on a loaded add-on", "[game][menu][addon-page]") {
    const AddonPageRow row =
        pageRowOf(addonRow("night-watch", AddonRowState::Mounted, "package.corrupt"));
    CHECK(row.code == std::nullopt);
    CHECK_FALSE(row.needsAttention);
}

TEST_CASE("a loaded add-on that saves otherwise does not say as usual",
          "[game][menu][addon-page]") {
    AddonRow row = addonRow("night-watch", AddonRowState::Mounted);
    row.saveEffect = SaveEffect::More;
    CHECK(contentOf(Rows{row}).rows.at(0).saves == std::nullopt);
}

TEST_CASE("a code longer than any that the game has is whole", "[game][menu][addon-page]") {
    const std::string code = "store." + std::string(AddonPageLimits::kLongestCode - 5, 'm');
    REQUIRE(code.size() == 24);
    CHECK(pageRowOf(addonRow("night-watch", AddonRowState::LeftOut, code)).code == code);
}
