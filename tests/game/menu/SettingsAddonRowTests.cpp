#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/assets/BitmapFont.h"
#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/platform/Input.h"
#include "engine/ui/TextPainter.h"

#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/config/ControlProfiles.h"
#include "game/config/GameConfig.h"
#include "game/menu/AddonPageStage.h"
#include "game/menu/SettingsMenu.h"
#include "game/menu/addons/AddonPageWordFlyweight.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using gdl::test::addon_page::addonRow;
using gdl::test::addon_page::ListPointer;
using gdl::test::addon_page::Rows;
using Codes = std::vector<s32>;
using Page = SettingsMenu::Page;
using Scope = SettingsMenu::Scope;

constexpr s32 kRootControlsCode = 3;
constexpr s32 kScreenWidth = 512;
constexpr s32 kParchmentMargin = 64;
constexpr std::string_view kLongLabel = "a label longer than every other one";
constexpr MenuInput kSelect{.select = true};
constexpr MenuInput kBack{.back = true};
constexpr MenuInput kDown{.down = true};
const Codes kUsualRows{0, 1, 2, 4, 3};
const Codes kUsualRowsAndTheAddons{0, 1, 2, 4, 3, SettingsMenu::kAddonsCode};

ListPointer listIn(std::optional<StoreMode> mode, Rows rows = {}) {
    return std::make_shared<const MountedAddonList>(
        MountedAddonList{.mode = mode, .settled = true, .rows = std::move(rows)});
}

ListPointer oneAddon() {
    return listIn(StoreMode::Writer, {addonRow("an-addon")});
}

BitmapFont wideFont() {
    std::vector<BitmapGlyph> glyphs;
    for (s32 letter = '!'; letter <= '~'; ++letter) {
        glyphs.push_back({letter, 24, 0, 0});
    }
    return BitmapFont::fromGlyphs(32, 12, std::move(glyphs));
}

StringTable wordsWithALongLabel() {
    const auto folder = test::scratchDirectory("settings-addon-row");
    std::ofstream(folder / "en.json")
        << "{\"" << AddonPageWordFlyweight::row(AddonPageWord::Title).id << "\": \"" << kLongLabel
        << "\"}";
    StringTable words;
    words.load(folder, "en");
    std::filesystem::remove_all(folder);
    return words;
}

struct OptionsStage {
    BitmapFont font = wideFont();
    test::FakeTexture texture{64, 64};
    TextPainter painter;
    GameConfig config;
    test::FakeSettings settings;
    SettingsMenu menu;

    explicit OptionsStage(ListPointer list) {
        painter.setFont(&font, &texture);
        settings.target = &config;
        settings.addonList = std::move(list);
    }

    void open(Scope scope = Scope::Title, const StringTable* words = nullptr) {
        menu.open(config, words, &settings, painter, {}, MenuDefinition::parchment(), scope);
    }

    const std::vector<MenuItem>& rows() const { return menu.menu().definition().items; }

    Codes codes() const {
        Codes codes;
        for (const MenuItem& row : rows()) {
            codes.push_back(row.code);
        }
        return codes;
    }

    s32 selectedCode() const { return rows().at(static_cast<usize>(menu.menu().selection())).code; }

    void focus(s32 code) {
        const auto row = std::ranges::find(rows(), code, &MenuItem::code);
        REQUIRE(row != rows().end());
        menu.menu().focus(static_cast<usize>(row - rows().begin()));
    }

    MenuEvent choose(s32 code) {
        focus(code);
        return menu.update(kSelect, 1);
    }

    MenuEvent press(Key key) {
        Input keyboard;
        keyboard.beginPoll();
        menu.update(readMenuInput(keyboard, config.menu), 1);
        keyboard.beginPoll();
        keyboard.setKey(key, true);
        return menu.update(readMenuInput(keyboard, config.menu), 1);
    }
};

} // namespace

TEST_CASE("the options have no row for add-ons when nobody tells of any",
          "[settings][addon-page]") {
    OptionsStage stage(nullptr);
    stage.open();
    CHECK(stage.codes() == kUsualRows);
    stage.menu.open(stage.config, nullptr, nullptr, stage.painter, {}, MenuDefinition::parchment());
    CHECK(stage.codes() == kUsualRows);
}

TEST_CASE("the title's options end with a row for add-ons when there is something to tell",
          "[settings][addon-page]") {
    const std::array lists{oneAddon(),
                           listIn(std::nullopt, {addonRow("an-addon")}),
                           listIn(StoreMode::Empty, {addonRow("an-addon")}),
                           listIn(StoreMode::Waiting),
                           listIn(StoreMode::Writer),
                           listIn(StoreMode::Unavailable)};
    for (usize list = 0; list < lists.size(); ++list) {
        CAPTURE(list);
        OptionsStage stage(lists.at(list));
        stage.open();
        CHECK(stage.codes() == kUsualRowsAndTheAddons);
        CHECK(stage.rows().back().text == AddonPageWordFlyweight::row(AddonPageWord::Title).id);
        CHECK(stage.rows().back().enabled);
        CHECK(stage.menu.menu().selection() == 0);
        CHECK(stage.settings.writes == 0);
    }
}

TEST_CASE("the title's options have no row for add-ons while there is nothing to tell",
          "[settings][addon-page]") {
    const std::array lists{listIn(StoreMode::Empty), listIn(std::nullopt)};
    for (usize list = 0; list < lists.size(); ++list) {
        CAPTURE(list);
        OptionsStage stage(lists.at(list));
        stage.open();
        CHECK(stage.codes() == kUsualRows);
    }
}

TEST_CASE("the settings of a game in play have no row for add-ons", "[settings][addon-page]") {
    OptionsStage stage(oneAddon());
    stage.open(Scope::Tower);
    CHECK(stage.codes() == kUsualRows);
    stage.open(Scope::Level);
    CHECK(stage.codes() == Codes{0, 1, 4, 3});
}

TEST_CASE("choosing the row for add-ons is handed on and leaves the options as they stand",
          "[settings][addon-page]") {
    OptionsStage stage(oneAddon());
    stage.open();
    const MenuEvent chosen = stage.choose(SettingsMenu::kAddonsCode);
    CHECK(chosen.action == MenuAction::Choice);
    CHECK(chosen.code == SettingsMenu::kAddonsCode);
    CHECK(stage.menu.opensAddons(chosen));
    CHECK(stage.menu.isOpen());
    CHECK(stage.menu.page() == Page::Root);
    CHECK(stage.selectedCode() == SettingsMenu::kAddonsCode);
    CHECK(stage.codes() == kUsualRowsAndTheAddons);

    const Rect area = stage.menu.menu().itemArea(kUsualRows.size());
    const MenuEvent clicked =
        stage.menu.update({.pointer = Vec2{area.x + area.width / 2.0f, area.y + area.height / 2.0f},
                           .pointerPressed = true},
                          1);
    CHECK(stage.menu.opensAddons(clicked));
    CHECK(stage.settings.writes == 0);
}

TEST_CASE("only the choice of the row for add-ons opens their page", "[settings][addon-page]") {
    OptionsStage stage(oneAddon());
    stage.open();
    for (const MenuAction action :
         {MenuAction::None, MenuAction::Moved, MenuAction::Back, MenuAction::Closed}) {
        CHECK_FALSE(stage.menu.opensAddons({.action = action, .code = SettingsMenu::kAddonsCode}));
    }
    for (const s32 code : kUsualRows) {
        CAPTURE(code);
        CHECK_FALSE(stage.menu.opensAddons({.action = MenuAction::Choice, .code = code}));
        stage.open();
        CHECK_FALSE(stage.menu.opensAddons(stage.choose(code)));
        CHECK(stage.menu.page() != Page::Root);
        CHECK_FALSE(stage.menu.opensAddons(
            {.action = MenuAction::Choice, .code = SettingsMenu::kAddonsCode}));
    }
}

TEST_CASE("no row of the controls and no key captured there opens the page of add-ons",
          "[settings][controls][addon-page]") {
    OptionsStage list(oneAddon());
    list.open();
    list.choose(kRootControlsCode);
    REQUIRE(list.menu.page() == Page::Controls);
    const Codes players = list.codes();
    CHECK(players.size() == 4);
    list.choose(players.front());
    const Codes rows = list.codes();
    const auto actions = static_cast<s32>(controlActions().size());
    for (s32 action = 0; action < actions; ++action) {
        CAPTURE(action);
        CHECK(std::ranges::contains(rows, action));
    }
    for (const s32 row : rows) {
        CAPTURE(row);
        OptionsStage stage(oneAddon());
        stage.open();
        stage.choose(kRootControlsCode);
        CHECK_FALSE(stage.menu.opensAddons(stage.choose(players.front())));
        CHECK_FALSE(stage.menu.opensAddons(stage.choose(row)));
        const MenuEvent captured = stage.press(Key::F3);
        CHECK_FALSE(stage.menu.opensAddons(captured));
        if (row < actions) {
            CHECK(captured.action == MenuAction::Choice);
            CHECK(captured.code == row);
        }
    }
    for (const s32 player : players) {
        CAPTURE(player);
        OptionsStage stage(oneAddon());
        stage.open();
        stage.choose(kRootControlsCode);
        CHECK_FALSE(stage.menu.opensAddons(stage.choose(player)));
    }
}

TEST_CASE("the row for add-ons comes and goes only when the first page is written again",
          "[settings][addon-page]") {
    OptionsStage stage(nullptr);
    stage.open();
    const auto visitTheControls = [&] {
        stage.choose(kRootControlsCode);
        REQUIRE(stage.menu.page() == Page::Controls);
        CHECK_FALSE(std::ranges::contains(stage.codes(), SettingsMenu::kAddonsCode));
        stage.menu.update(kBack, 1);
        REQUIRE(stage.menu.page() == Page::Root);
    };
    stage.settings.addonList = oneAddon();
    stage.menu.update({}, 1);
    stage.menu.update(kDown, 1);
    CHECK(stage.codes() == kUsualRows);
    visitTheControls();
    CHECK(stage.codes() == kUsualRowsAndTheAddons);

    stage.settings.addonList = listIn(StoreMode::Empty);
    stage.menu.update({}, 1);
    stage.menu.update(kDown, 1);
    CHECK(stage.codes() == kUsualRowsAndTheAddons);
    visitTheControls();
    CHECK(stage.codes() == kUsualRows);
    CHECK(stage.settings.writes == 0);
}

TEST_CASE("the title's options stay on their parchment with the row for add-ons",
          "[settings][addon-page]") {
    const StringTable words = wordsWithALongLabel();
    OptionsStage stage(oneAddon());
    stage.open(Scope::Title, &words);
    REQUIRE(stage.rows().back().text == kLongLabel);
    const OptionMenu& menu = stage.menu.menu();
    const MenuDefinition& definition = menu.definition();
    REQUIRE(definition.fitBottom > 0);
    CHECK_FALSE(menu.scrolls());
    CHECK(menu.itemY(0) >= menu.titleBottom());
    for (usize row = 0; row < stage.rows().size(); ++row) {
        CAPTURE(row);
        CHECK(menu.itemX(row) +
                  stage.painter.measure(stage.rows().at(row).text, definition.scale) <=
              kScreenWidth - kParchmentMargin);
        CHECK(menu.itemY(row) + menu.lineHeight() <= definition.fitBottom);
    }
}

TEST_CASE(
    "each page that chooses a look has room for the mark, and shrinks its title but the HUD's",
    "[settings]") {
    constexpr s32 kGameCode = 1;
    constexpr s32 kHudCode = 6;
    constexpr s32 kShopLookCode = 7;
    constexpr s32 kTitleBackdropCode = 8;
    const std::string label = "a-look-with-a-rather-long-name";
    const MenuDefinition parchment = MenuDefinition::parchment();
    const auto pageOf = [&](s32 code) {
        OptionsStage stage(nullptr);
        stage.settings.hudOffers = {{.id = "a-look", .label = label, .usable = true}};
        stage.settings.shopOffers = {{.id = "a-look", .label = label, .usable = true}};
        stage.settings.titleBackdropOffers = {{.id = "a-look", .label = label, .usable = true}};
        stage.open();
        stage.choose(kGameCode);
        stage.choose(code);
        const MenuDefinition& page = stage.menu.menu().definition();
        CHECK(page.items.size() == 2);
        CHECK(page.items.back().text == label);
        const auto room = static_cast<f32>(kScreenWidth - parchment.x - kParchmentMargin);
        CHECK(page.scale == room / static_cast<f32>(stage.painter.measure(label + " ~", 1)));
        return page;
    };
    CHECK(pageOf(kHudCode).fitWidth == parchment.fitWidth);
    CHECK(pageOf(kShopLookCode).fitWidth == parchment.backdropWidth);
    CHECK(pageOf(kTitleBackdropCode).fitWidth == parchment.backdropWidth);
}
