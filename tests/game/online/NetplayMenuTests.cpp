#include <optional>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/ui/Canvas.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/online/NetplayMenu.h"

using namespace gdl;
using namespace gdl::game;
namespace {
/** What the shown page's rows read, top to bottom. */
std::vector<std::string> labels(const NetplayMenu& menu) {
    std::vector<std::string> shown;
    for (usize row = 0; row < menu.rows(); ++row) {
        shown.push_back(menu.label(row));
    }
    return shown;
}
/** Where what was drawn from the progress bar's top edge starts and ends. */
std::set<f32> barEdges(const test::FakeRenderDevice& device) {
    std::set<f32> edges;
    for (const auto& draw : device.draws) {
        for (const auto& vertex : draw.vertices) {
            if (vertex.position.y == NetplayMenu::kProgressBarArea.y) {
                edges.insert(vertex.position.x);
            }
        }
    }
    return edges;
}
} // namespace
TEST_CASE("netplay host can start alone after selecting characters, without a Ready step",
          "[netplay][netplay-menu]") {
    test::FakeRenderDevice device;
    const StringTable strings;
    NetplayMenu menu;
    NetplayMenu::View view;
    MenuInput confirm;
    confirm.select = true;
    MenuInput down;
    down.down = true;
    MenuInput left;
    left.left = true;
    menu.show(device, strings, view);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Host);
    menu.update(down);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Join);
    view.page = NetplayMenu::Page::Host;
    view.invitation = std::string(300, 'a');
    view.connected = true;
    view.players = 2;
    menu.show(device, strings, view);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Copy);
    menu.update(down);
    const auto setting = menu.update(left);
    CHECK(setting.action == NetplayMenu::Action::Capacity);
    CHECK(setting.direction == -1);
    menu.update(down);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::GameSettings);
    menu.update(down);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::SelectCharacters);
    menu.update(down);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Leave);
    view.players = 1;
    view.selected = true;
    view.canStart = true;
    menu.show(device, strings, view);
    MenuInput up;
    up.up = true;
    menu.update(up);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Start);
    CHECK(menu.view().invitation == view.invitation);
    menu.render(device, makeScreenProjection(1280, 720), 1280, 720);
    CHECK_FALSE(device.draws.empty());
}
TEST_CASE("the game settings page lets the host set the rules and a guest read them",
          "[netplay][netplay-menu][room-settings]") {
    test::FakeRenderDevice device;
    const StringTable strings;
    NetplayMenu menu;
    NetplayMenu::View view;
    view.page = NetplayMenu::Page::Settings;
    view.host = true;
    view.connected = true;
    view.rules = {"Rage Mode", "Calm Mode"};
    view.settings.mechanics = 0b10;
    menu.show(device, strings, view);
    REQUIRE(menu.rows() == 6);
    MenuInput confirm;
    confirm.select = true;
    MenuInput down;
    down.down = true;
    MenuInput right;
    right.right = true;
    const auto difficulty = menu.update(right);
    CHECK(difficulty.action == NetplayMenu::Action::Difficulty);
    CHECK(difficulty.direction == 1);
    menu.update(down);
    CHECK(menu.update(right).action == NetplayMenu::Action::FriendlyFire);
    menu.update(down);
    CHECK(menu.update(right).action == NetplayMenu::Action::Camera);
    // A row each for the mechanics the build offers a room, by bit.
    for (const u8 rule : {0, 1}) {
        menu.update(down);
        const auto event = menu.update(right);
        CHECK(event.action == NetplayMenu::Action::Rule);
        CHECK(event.direction == 1);
        CHECK(event.rule == rule);
    }
    menu.update(down);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Back);
    // A guest reads the rules: every row but Back is greyed, so the cursor rests on Back.
    view.host = false;
    view.page = NetplayMenu::Page::Settings;
    menu.show(device, strings, view);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Back);
    menu.update(down);
    CHECK(menu.update(right).action == NetplayMenu::Action::None);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Back);
    // The joined page reaches the same page, read only: its first live row.
    view.page = NetplayMenu::Page::Guest;
    menu.show(device, strings, view);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::GameSettings);
    menu.render(device, makeScreenProjection(1280, 720), 1280, 720);
    CHECK_FALSE(device.draws.empty());
}

TEST_CASE("online menu mouse hitboxes honor letterboxing and disabled actions",
          "[netplay][netplay-menu]") {
    test::FakeRenderDevice device;
    const StringTable strings;
    NetplayMenu menu;
    NetplayMenu::View view;
    MenuInput confirm;
    confirm.select = true;
    MenuInput escape;
    escape.escape = true;
    view.page = NetplayMenu::Page::Join;
    menu.show(device, strings, view);
    const auto projection = makeLetterboxProjection(640, 448, 1920, 1080);
    menu.render(device, projection, 640, 448);
    const auto transform = makeVirtualScreenTransform(projection, 512, 384, 640, 448);
    const auto area = NetplayMenu::rowArea(2);
    const auto clip = transform * Vec4{area.x + 10, area.y + 10, 0.5f, 1};
    MenuInput click;
    click.pointer = (Vec2{clip} + Vec2{1}) / 2.0f;
    click.pointerNormalized = true;
    click.pointerPressed = true;
    CHECK(menu.update(click).action == NetplayMenu::Action::None);
    view.invitation = "private-ticket";
    menu.show(device, strings, view);
    CHECK(menu.update(click).action == NetplayMenu::Action::Connect);
    view.page = NetplayMenu::Page::Finished;
    menu.show(device, strings, view);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::ReturnTitle);
    CHECK(menu.update(escape).action == NetplayMenu::Action::Back);
    view.status = std::string(300, '\n');
    CHECK_NOTHROW(menu.show(device, strings, view));
    view.page = NetplayMenu::Page::Choose;
    view.available = false;
    menu.show(device, strings, view);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::Back);
}

TEST_CASE("the online game's finished page offers only the return to the title",
          "[netplay][netplay-menu]") {
    test::FakeRenderDevice device;
    const StringTable strings;
    NetplayMenu menu;
    NetplayMenu::View view;
    view.page = NetplayMenu::Page::Finished;
    menu.show(device, strings, view);
    CHECK(menu.rows() == 1);
    MenuInput confirm;
    confirm.select = true;
    CHECK(menu.update(confirm).action == NetplayMenu::Action::ReturnTitle);
    MenuInput up;
    up.up = true;
    menu.update(up);
    CHECK(menu.update(confirm).action == NetplayMenu::Action::ReturnTitle);
}

TEST_CASE("the online pages read the shipped text table, naming difficulties as the original",
          "[netplay][netplay-menu][text]") {
    StringTable strings;
    if (!strings.load(test::dataDirectory() / "text", "en")) {
        SKIP("data/text/en.json is not available");
    }
    test::FakeRenderDevice device;
    NetplayMenu menu;
    NetplayMenu::View view;
    view.localPlayers = 2;
    menu.show(device, strings, view);
    CHECK(menu.title() == "Netplay");
    CHECK(labels(menu) ==
          std::vector<std::string>{"Host Game", "Join Game", "Local players    < 2 >", "Back"});
    view.page = NetplayMenu::Page::Host;
    view.players = 3;
    menu.show(device, strings, view);
    CHECK(menu.title() == "Host Game");
    CHECK(labels(menu) == std::vector<std::string>{"Copy invitation code",
                                                   "Player limit    < 4 >    (3 joined)",
                                                   "Game Settings", "Select 2 local character(s)",
                                                   "Start Game", "Leave Room"});
    view.page = NetplayMenu::Page::Guest;
    view.selected = true;
    menu.show(device, strings, view);
    CHECK(menu.title() == "Joined Game");
    CHECK(labels(menu) ==
          std::vector<std::string>{"Connected to host", "Player limit    < 4 >    (3 joined)",
                                   "Game Settings", "Select 2 local character(s)", "Leave Room"});
    // The difficulties are the Difficulty page's, the original's words (GC OPTMENU 0x8011EC94:
    // Easy 0x80347550, Medium 0x80347558, Hard 0x80347560); a room rule is a switch's Off or On.
    view.page = NetplayMenu::Page::Settings;
    view.rules = {"Rage Mode", "Calm Mode"};
    view.settings.mechanics = 0b01;
    menu.show(device, strings, view);
    CHECK(menu.title() == "Game Settings");
    CHECK(labels(menu) == std::vector<std::string>{"Difficulty    < Medium >",
                                                   "Friendly fire    < Off >",
                                                   "Camera    < Shared >", "Rage Mode    < On >",
                                                   "Calm Mode    < Off >", "Back"});
    view.settings.difficulty = 0;
    view.settings.friendlyFire = 1;
    view.settings.camera = 1;
    menu.show(device, strings, view);
    CHECK(menu.label(0) == "Difficulty    < Easy >");
    CHECK(menu.label(1) == "Friendly fire    < Stun >");
    CHECK(menu.label(2) == "Camera    < Solo >");
    view.settings.difficulty = 2;
    view.settings.friendlyFire = 2;
    menu.show(device, strings, view);
    CHECK(menu.label(0) == "Difficulty    < Hard >");
    CHECK(menu.label(1) == "Friendly fire    < Damage >");
    view.page = NetplayMenu::Page::Join;
    menu.show(device, strings, view);
    CHECK(menu.title() == "Join Game");
    CHECK(labels(menu) ==
          std::vector<std::string>{"Paste invitation code", "Clear code", "Connect", "Back"});
    view.page = NetplayMenu::Page::Finished;
    menu.show(device, strings, view);
    CHECK(menu.title() == "Online Session Ended");
    CHECK(labels(menu) == std::vector<std::string>{"Return to Title"});
    view.page = NetplayMenu::Page::Leave;
    menu.show(device, strings, view);
    CHECK(menu.title() == "Leave the online game?");
    CHECK(labels(menu) == std::vector<std::string>{"Cancel", "Leave Game"});
}

TEST_CASE("guests can read settings while catching up and leave after choosing their characters",
          "[netplay][netplay-menu][invitation]") {
    test::FakeRenderDevice device;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    NetplayMenu menu;
    NetplayMenu::View view;
    view.page = NetplayMenu::Page::Guest;
    menu.show(device, strings, view);
    MenuInput select;
    select.select = true;
    MenuInput down;
    down.down = true;
    CHECK(menu.update(select).action == NetplayMenu::Action::Leave);
    view.connected = true;
    menu.show(device, strings, view);
    CHECK(menu.update(select).action == NetplayMenu::Action::SelectCharacters);
    menu.progress(device, strings, std::nullopt, 0, 0.0f);
    CHECK(menu.progressShare() == 0.0f);
    view.selected = true;
    view.status = strings.get("netplay.waitingToJoin");
    menu.show(device, strings, view);
    CHECK(menu.view().status == "Waiting to join the session.");
    CHECK(menu.update(select).action == NetplayMenu::Action::GameSettings);
    menu.update(down);
    CHECK(menu.update(select).action == NetplayMenu::Action::Leave);
    menu.progress(device, strings, std::nullopt, 0, 0.5f);
    CHECK(menu.progressShare() == 0.5f);
    CHECK(menu.progressCount().empty());
    CHECK(menu.progressFile().empty());
    menu.render(device, makeScreenProjection(1280, 720), 1280, 720);
    const auto& bar = NetplayMenu::kProgressBarArea;
    CHECK(barEdges(device).contains(bar.x + bar.width * 0.5f));
    menu.progress(device, strings, std::nullopt, 0, 1.5f);
    CHECK(menu.progressShare() == 1.0f);
    menu.progress(device, strings, std::nullopt, 0);
    CHECK_FALSE(menu.progressShare());
}

TEST_CASE("the online pages take a translation's words and show an entry that does not format",
          "[netplay][netplay-menu][text]") {
    const auto dir = test::scratchDirectory("netplay-menu-words");
    writeTextFile(dir / "en.json",
                  R"json({"netplay.host": "Heberger", "netplay.localPlayers": "Joueurs",
        "netplay.joinedCount": "({} ici)", "netplay.selectCharacters": "Choisir {x}",
        "settings.difficulty": "Niveau", "settings.normal": "Moyen", "settings.on": "Oui"})json");
    StringTable strings;
    REQUIRE(strings.load(dir, "en"));
    test::FakeRenderDevice device;
    NetplayMenu menu;
    NetplayMenu::View view;
    menu.show(device, strings, view);
    CHECK(menu.title() == "netplay.title"); // an id the table lacks reads as itself
    CHECK(menu.label(0) == "Heberger");
    CHECK(menu.label(2) == "Joueurs    < 1 >");
    view.page = NetplayMenu::Page::Host;
    view.players = 2;
    menu.show(device, strings, view);
    CHECK(menu.title() == "Heberger");
    CHECK(menu.label(1) == "netplay.playerLimit    < 4 >    (2 ici)");
    CHECK(menu.label(3) == "Choisir {x}");
    view.page = NetplayMenu::Page::Settings;
    view.rules = {"Rage"};
    view.settings.mechanics = 1;
    menu.show(device, strings, view);
    CHECK(menu.label(0) == "Niveau    < Moyen >");
    CHECK(menu.label(3) == "Rage    < Oui >");
}

TEST_CASE("the online pages show the native asset check's file, bar and count as it runs",
          "[netplay][netplay-menu][text]") {
    using Stage = NativeTreeProgress::Stage;
    StringTable strings;
    if (!strings.load(test::dataDirectory() / "text", "en")) {
        SKIP("data/text/en.json is not available");
    }
    test::FakeRenderDevice device;
    NetplayMenu menu;
    NetplayMenu::View view;
    view.page = NetplayMenu::Page::Host;
    menu.show(device, strings, view);
    CHECK_FALSE(menu.progressShare());

    // Nothing told yet: the check's name alone, over an empty bar.
    menu.progress(device, strings, NativeTreeProgress{}, 0);
    CHECK(menu.progressCount() == "Checking native assets...");
    CHECK(menu.progressFile().empty());
    CHECK(menu.progressShare() == 0.0f);

    // The words wait for the refresh within a stage.
    const NativeTreeProgress listing{.files = 5, .file = "LEVELS/A.WAD"};
    menu.progress(device, strings, listing, 0.05);
    CHECK(menu.progressCount() == "Checking native assets...");
    menu.progress(device, strings, listing, NetplayMenu::kProgressRefreshSeconds);
    CHECK(menu.progressCount() == "Listing native assets... 5");
    CHECK(menu.progressFile() == "LEVELS/A.WAD");

    // A new stage shows at once; reading fills the bar by the bytes read, at every call.
    const NativeTreeProgress reading{.stage = Stage::Reading,
                                     .files = 1,
                                     .totalFiles = 4,
                                     .bytes = 25,
                                     .totalBytes = 100,
                                     .file = "AUDIO/B.VBK"};
    menu.progress(device, strings, reading, 0);
    CHECK(menu.progressCount() == "Reading native assets... 1 / 4");
    CHECK(menu.progressFile() == "AUDIO/B.VBK");
    CHECK(menu.progressShare() == 0.25f);
    const auto textures = device.texturesCreated;
    auto further = reading;
    further.files = 2;
    further.bytes = 50;
    menu.progress(device, strings, further, 0.01);
    CHECK(menu.progressShare() == 0.5f);
    CHECK(menu.progressCount() == "Reading native assets... 1 / 4");
    CHECK(device.texturesCreated == textures);
    device.draws.clear();
    menu.render(device, makeScreenProjection(1280, 720), 1280, 720);
    const auto& bar = NetplayMenu::kProgressBarArea;
    CHECK(barEdges(device) == std::set<f32>{bar.x, bar.x + (bar.width / 2), bar.right()});

    // Comparing fills it by the files stamped; a long name loses its middle.
    const std::string named = "LEVELS/" + std::string(80, 'x') + "/LAST.WAD";
    const NativeTreeProgress comparing{
        .stage = Stage::Comparing, .files = 3, .totalFiles = 4, .file = named};
    menu.progress(device, strings, comparing, 0);
    CHECK(menu.progressCount() == "Checking native assets... 3 / 4");
    CHECK(menu.progressShare() == 0.75f);
    CHECK(menu.progressFile().size() == 64);
    CHECK(menu.progressFile() == named.substr(0, 20) + "..." + named.substr(named.size() - 41));

    // Once it is gone nothing of it is drawn.
    menu.progress(device, strings, std::nullopt, 0);
    CHECK_FALSE(menu.progressShare());
    CHECK(menu.progressCount().empty());
    CHECK(menu.progressFile().empty());
    device.draws.clear();
    menu.render(device, makeScreenProjection(1280, 720), 1280, 720);
    CHECK(barEdges(device).empty());
}
