#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/audio/SoundPlayer.h"
#include "engine/io/File.h"
#include "engine/net/ClosingTransports.h"
#include "engine/platform/Paths.h"
#include "engine/platform/Window.h"
#include "engine/render/ThreadedRenderDevice.h"

#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/app/NativeOnlineIdentity.h"
#include "game/app/OnlineRun.h"
#include "game/app/Scenario.h"
#include "game/characters/ClassData.h"
#include "game/characters/Party.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/online/TowerShopVisits.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/tower/TowerGateways.h"

namespace {
using namespace gdl;
using namespace gdl::game;

SessionInputs::Frame hostInput(const OnlineRun& host, SessionInputs::Frame input = {}) {
    const auto* scene = host.consoleScene();
    if (scene && scene->isOpen() && host.simulatedTick() % 15 == 0 &&
        scene->dialogue().messageActive()) {
        input[0].menu.buttonPressed = true;
    }
    return input;
}

void exerciseLobby(RenderDevice& hostDevice, RenderDevice& guestDevice,
                   const std::function<void()>& frameFinished) {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const GameConfig config;
    LevelCatalog levels;
    REQUIRE(levels.load(root));
    GameServices context;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    context.strings = &strings;
    context.config = &config;
    context.levels = &levels;
    context.unpackedRoot = root;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    context.sounds = &sounds;
    context.movieMixer = &mixer;
    OnlineRun host;
    OnlineRun guest;
    REQUIRE(host.openLobby(hostDevice, context, OnlineRun::Links{}, {}, "test",
                           std::string(64, 'a'), 1, true));
    const auto pump = [&](const auto& finished) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!finished() && std::chrono::steady_clock::now() < deadline) {
            host.update(hostInput(host), {});
            guest.update({}, {});
            REQUIRE(hostDevice.beginFrame());
            REQUIRE(guestDevice.beginFrame());
            host.render(hostDevice, Mat4{1}, 640, 448, 1.0 / 60, 1);
            guest.render(guestDevice, Mat4{1}, 640, 448, 1.0 / 60, 1);
            hostDevice.endFrame();
            guestDevice.endFrame();
            hostDevice.waitIdle();
            guestDevice.waitIdle();
            frameFinished();
            std::array<f32, 1600> audio{};
            sounds.update();
            mixer.mix(audio);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE(finished());
    };
    pump([&] { return !host.lobby().invitation.empty(); });
    CHECK_FALSE(host.lobby().selected);
    CHECK_FALSE(host.lobby().canStart);
    REQUIRE_FALSE(host.start());
    REQUIRE(guest.openLobby(guestDevice, context, OnlineRun::Links{}, host.lobby().invitation,
                            "test", std::string(64, 'a'), 1, true));
    pump([&] { return guest.lobby().connected && host.lobby().players == 2; });
    CHECK(host.canInvite());
    CHECK_FALSE(guest.canInvite());
    CHECK(guest.invitation().empty());
    CHECK(guest.status().empty());
    PartyMember first;
    first.player = 0;
    first.save.name = "HOST";
    first.save.progress().health = 1000;
    auto second = first;
    second.player = 2;
    second.save.name = "GUEST";
    second.save.color = 1;
    REQUIRE(host.select(std::array{first}));
    REQUIRE(guest.select(std::array{second}));
    CHECK_FALSE(host.settings({2, 2, 1, 1, 1})); // a mechanic this build does not offer
    REQUIRE(host.settings({2, 2, 1, 1, 0}));
    pump([&] { return guest.lobby().settings == RoomSettings{2, 2, 1, 1, 0}; });
    CHECK_FALSE(host.canInvite());
    CHECK(host.invitation().empty());
    CHECK(guest.status() == "Waiting to join the session.");
    pump([&] { return host.lobby().canStart; });
    REQUIRE(host.start());
    pump([&] {
        return host.playing() && guest.playing() && host.status().empty() && guest.status().empty();
    });
    REQUIRE(host.pause(0));
    for (s32 tick = 0; tick < 120; ++tick) {
        host.update({}, {});
        guest.update({}, {});
    }
    CHECK(host.status().empty());
    CHECK(guest.status().empty());
    host.menuOver(true, "Leaving closes the room for everyone.");
    host.update({}, {});
    CHECK(host.status() == "Leaving closes the room for everyone.");
    host.menuOver(false);
    host.resume();
    host.update({}, {});
    CHECK(host.pausedDevices() == 0);
    CHECK(host.status().empty());
    REQUIRE(guest.pause(2));
    guest.update({}, {});
    CHECK(guest.status().empty());
    guest.notify("HOST has disconnected from the session.");
    guest.update({}, {});
    CHECK(guest.status() == "HOST has disconnected from the session.");
    guest.menuOver(true, "Leaving closes the room for everyone.");
    guest.update({}, {});
    CHECK(guest.status() == "HOST has disconnected from the session.");
    guest.menuOver(false);
    guest.resume();
    guest.update({}, {});
    CHECK(guest.pausedDevices() == 0);
    hostDevice.waitIdle();
    guestDevice.waitIdle();
}

TEST_CASE("the network line reads the ping alone", "[netplay][online-run]") {
    CHECK(OnlineRun::networkSummary(12) == "12 ms");
    CHECK(OnlineRun::networkSummary(140) == "140 ms");
    CHECK(OnlineRun::networkSummary(-1) == "ping ?");
}

TEST_CASE("connection boxes show every other machine's players in seat order",
          "[netplay][online-run][peer-links]") {
    using Peer = OnlineRun::LinkPeer;
    using Row = PeerLinkPanel::Row;
    std::array<std::optional<CharacterProfile>, 4> party;
    const auto profile = [](const char* name, s32 color) {
        CharacterProfile result;
        result.name = name;
        result.color = color;
        return result;
    };
    party[0] = profile("HOST", 0);
    party[1] = profile("COUCH", 1);
    party[2] = profile("ONE_B", 2);
    party[3] = profile("TWO", 3);
    SECTION("the host shows only its guests, each on that guest's link") {
        // The host plays seats 0 and 1; a machine never lists itself.
        const std::array peers{Peer{2, {2}, 40, 20'000U}, Peer{3, {3}, 75, {}}};
        const auto rows = OnlineRun::linkRows(peers, party);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0] == Row{"ONE B", playerColor(2), 40}); // written as over the head
        CHECK(rows[1] == Row{"TWO", playerColor(3), 75});
    }
    SECTION("a guest shows the host's players first, then the other guests by seat") {
        const std::array peers{Peer{3, {3}, 12, {}}, Peer{1, {0, 1}, 40, {}}};
        const auto rows = OnlineRun::linkRows(peers, party);
        REQUIRE(rows.size() == 3);
        CHECK(rows[0] == Row{"HOST", playerColor(0), 40});
        CHECK(rows[1] == Row{"COUCH", playerColor(1), 40});
        CHECK(rows[2] == Row{"TWO", playerColor(3), 12});
    }
    SECTION("a guest whose inputs come through the host reads twice their age") {
        const auto ping = [&](std::optional<u32> age) {
            const std::array peers{Peer{3, {3}, std::nullopt, age}};
            const auto rows = OnlineRun::linkRows(peers, party);
            REQUIRE(rows.size() == 1);
            return rows[0].pingMs;
        };
        CHECK(ping(45'000U) == 90);
        CHECK(ping(45'400U) == 91);
        CHECK(ping(std::nullopt) == -1); // nothing has come yet
        CHECK(ping(1'000'000U) == 267);  // never past the exchange's longest age, twice
    }
    SECTION("a link not yet measured reads unknown rather than an estimate") {
        const std::array peers{Peer{3, {3}, -1, 45'000U}};
        CHECK(OnlineRun::linkRows(peers, party)[0].pingMs == -1);
    }
    SECTION("a quiet machine reads unknown and a dropped one leaves the stack") {
        const std::array peers{Peer{1, {0, 1}, 40, 20'000U, true},
                               Peer{3, {3}, 12, {}, false, true}};
        const auto rows = OnlineRun::linkRows(peers, party);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0] == Row{"HOST", playerColor(0), -1});
        CHECK(rows[1] == Row{"COUCH", playerColor(1), -1});
    }
    SECTION("a seat with no character shows no box") {
        party[1].reset();
        const std::array peers{Peer{1, {0, 1}, 40, {}}};
        const auto rows = OnlineRun::linkRows(peers, party);
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].name == "HOST");
    }
}

TEST_CASE("a stall is announced after a second with the seconds left to its deadline",
          "[netplay][online-run]") {
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    const auto pattern = strings.get("netplay.stall");
    CHECK_FALSE(OnlineRun::stallNotice(0.0, pattern));
    CHECK_FALSE(OnlineRun::stallNotice(0.9, pattern));
    CHECK(OnlineRun::stallNotice(1.0, pattern) == "Waiting for another player... 14s");
    CHECK(OnlineRun::stallNotice(7.5, pattern) == "Waiting for another player... 8s");
    CHECK(OnlineRun::stallNotice(14.99, pattern) == "Waiting for another player... 1s");
    CHECK(OnlineRun::stallNotice(20.0, pattern) == "Waiting for another player... 0s");
    CHECK(OnlineRun::stallNotice(10.0, "Attente: {}") == "Attente: 5");
    CHECK(OnlineRun::stallNotice(10.0, "Attente: {") == "Attente: {");
}

TEST_CASE("an early guest joins a menu host without a readiness step",
          "[netplay][online-lobby][assets][serial]") {
    REQUIRE(NativeOnlineIdentity::prepareProcessNumeric());
    const bool threaded = GENERATE(false, true);
    auto hostBackend = std::make_unique<test::FakeRenderDevice>();
    auto guestBackend = std::make_unique<test::FakeRenderDevice>();
    auto& host = *hostBackend;
    auto& guest = *guestBackend;
    std::unique_ptr<RenderDevice> hostRenderer = std::move(hostBackend);
    std::unique_ptr<RenderDevice> guestRenderer = std::move(guestBackend);
    if (threaded) {
        hostRenderer =
            std::make_unique<ThreadedRenderDevice>(std::move(hostRenderer), Extent2D{640, 448});
        guestRenderer =
            std::make_unique<ThreadedRenderDevice>(std::move(guestRenderer), Extent2D{640, 448});
    }
    exerciseLobby(*hostRenderer, *guestRenderer, [&] {
        host.draws.clear();
        guest.draws.clear();
    });
    // Clearing the loading or pause notice must remove its texture, not upload
    // the zero-sized image returned by the font renderer for empty text.
    CHECK(host.emptyTexturesCreated == 0);
    CHECK(guest.emptyTexturesCreated == 0);
}

TEST_CASE("online lobby starts and resumes on host and guest Vulkan renderers",
          "[netplay][online-lobby-gpu][gpu][assets]") {
    REQUIRE(NativeOnlineIdentity::prepareProcessNumeric());
    (void)test::assetOrSkip("WEAPONS/ANIM.PS2");
    const bool threaded = GENERATE(false, true);
    REQUIRE(glfwInit() == GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
    auto hostWindow = createGlfwWindow({.title = "Online host test", .width = 640, .height = 448});
    auto guestWindow =
        createGlfwWindow({.title = "Online guest test", .width = 640, .height = 448});
    glfwDefaultWindowHints();
    RenderDeviceDesc desc;
    desc.enableValidation = true;
    desc.shaderDirectory = paths::executableDirectory() / "shaders";
    auto hostRenderer = createVulkanRenderDevice(*hostWindow, desc);
    auto guestRenderer = createVulkanRenderDevice(*guestWindow, desc);
    if (threaded) {
        hostRenderer =
            std::make_unique<ThreadedRenderDevice>(std::move(hostRenderer), Extent2D{640, 448});
        guestRenderer =
            std::make_unique<ThreadedRenderDevice>(std::move(guestRenderer), Extent2D{640, 448});
    }
    exerciseLobby(*hostRenderer, *guestRenderer, [&] { hostWindow->pollEvents(); });
}

TEST_CASE("three real iroh menu peers run four split-seat players and play on when one departs",
          "[netplay][online-lobby][online-lobby-multipeer][assets][serial]") {
    REQUIRE(NativeOnlineIdentity::prepareProcessNumeric());
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    LevelCatalog levels;
    StringTable strings;
    REQUIRE(levels.load(root));
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    std::array<GameConfig, 3> configs;
    std::array<GameServices, 3> contexts;
    std::array<test::RecordingPartyStore, 3> stores;
    std::array<test::RecordingUnlocks, 3> unlocks;
    std::array<std::unique_ptr<test::FakeRenderDevice>, 3> devices;
    ClosingTransports closingTransports;
    std::array<std::unique_ptr<OnlineRun>, 3> runs;
    for (usize peer = 0; peer < runs.size(); ++peer) {
        configs[peer].game.autoSave = true;
        configs[peer].multiplayer.hostDifficulty = peer == 0 ? 0 : 2;
        configs[peer].multiplayer.hostFriendlyFire =
            peer == 0 ? MultiplayerMode::Hurt : MultiplayerMode::Normal;
        contexts[peer].config = &configs[peer];
        contexts[peer].strings = &strings;
        contexts[peer].levels = &levels;
        contexts[peer].unpackedRoot = root;
        devices[peer] = std::make_unique<test::FakeRenderDevice>();
        devices[peer]->recordDraws = false;
        runs[peer] = std::make_unique<OnlineRun>();
    }
    std::array<SessionInputs::Frame, 3> input{};
    // These are physical local devices, not the canonical seats assigned by
    // HostedRoom. Exercise the real bootstrap's two-seat host plus two guests.
    input[0][0].movieSkipPressed = input[0][3].movieSkipPressed = true;
    input[1][2].movieSkipPressed = input[2][1].movieSkipPressed = true;
    std::array<bool, 3> active{true, true, true};
    auto due = std::chrono::steady_clock::now();
    const auto step = [&] {
        for (usize peer = 0; peer < runs.size(); ++peer) {
            if (!active[peer]) {
                continue;
            }
            runs[peer]->update(peer == 0 ? hostInput(*runs[peer], input[peer]) : input[peer], {});
            REQUIRE(devices[peer]->beginFrame());
            runs[peer]->render(*devices[peer], Mat4{1}, 640, 448, 1.0 / 60, 1);
            devices[peer]->endFrame();
        }
        const auto now = std::chrono::steady_clock::now();
        due = std::max(due + std::chrono::nanoseconds(16'666'667), now);
        std::this_thread::sleep_until(due);
    };
    const auto pump = [&](const auto& finished, bool expectHealthy = true) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        while (!finished() && std::chrono::steady_clock::now() < deadline) {
            step();
            if (expectHealthy) {
                for (usize peer = 0; peer < runs.size(); ++peer) {
                    if (!active[peer]) {
                        continue;
                    }
                    INFO("peer=" << peer + 1 << " status=" << runs[peer]->status());
                    REQUIRE(runs[peer]->lobby().page != NetplayMenu::Page::Finished);
                }
            }
        }
        REQUIRE(finished());
    };
    const auto links = [&](usize peer) {
        return OnlineRun::Links{.unlocks = &unlocks[peer],
                                .store = &stores[peer],
                                .closingTransports = &closingTransports};
    };
    REQUIRE(runs[0]->openLobby(*devices[0], contexts[0], links(0), {}, "test", std::string(64, 'a'),
                               2, true));
    pump([&] { return runs[0]->lobby().connected; });
    CHECK(runs[0]->lobby().settings.difficulty == 0);
    CHECK(runs[0]->lobby().settings.friendlyFire == static_cast<u8>(MultiplayerMode::Hurt));
    const auto member = [](s32 device, s32 character, const char* name) {
        PartyMember result;
        result.player = device;
        result.slot = static_cast<usize>(10 + device);
        result.save.name = name;
        result.save.character = character;
        result.save.color = character;
        result.save.progress().health = 1000;
        return result;
    };
    REQUIRE(runs[0]->select(std::array{member(0, 0, "HOST"), member(3, 1, "LOCAL")}));
    const RoomSettings rules{4, 2, 1};
    REQUIRE(runs[0]->settings(rules));
    pump([&] { return runs[0]->lobby().canStart && runs[0]->lobby().settings == rules; });
    REQUIRE(runs[0]->start());
    pump([&] { return runs[0]->playing() && runs[0]->confirmedTick() >= 90; });
    REQUIRE(runs[0]->inputLead() == 0);
    REQUIRE(runs[0]->canInvite());
    const auto invitation = runs[0]->invitation();
    const auto connect = [&](usize peer) {
        REQUIRE(runs[peer]->openLobby(*devices[peer], contexts[peer], links(peer), invitation,
                                      "test", std::string(64, 'a'), 1, true));
        pump([&] { return runs[peer]->lobby().connected; });
        CHECK(runs[peer]->lobby().settings == rules);
        CHECK_FALSE(runs[peer]->canInvite());
    };
    connect(1);
    connect(2);
    pump([&] { return runs[0]->lobby().players == 4; });
    CHECK_FALSE(runs[0]->canInvite());
    {
        test::FakeRenderDevice rejectedDevice;
        OnlineRun rejected;
        REQUIRE(rejected.openLobby(rejectedDevice, contexts[1], {}, invitation, "test",
                                   std::string(64, 'a'), 1, true));
        pump([&] {
            rejected.update({}, {});
            return rejected.lobby().page == NetplayMenu::Page::Finished;
        });
        CHECK(rejected.status() == "Room has no free player slots. Escape exits.");
        CHECK(runs[0]->playing());
    }
    REQUIRE(runs[1]->select(std::array{member(2, 2, "GUEST1")}));
    REQUIRE(runs[2]->select(std::array{member(1, 3, "GUEST2")}));
    pump([&] {
        return std::ranges::all_of(runs, [](const auto& run) {
            return run->playing() && run->status().empty() && run->confirmedTick() >= 90;
        });
    });
    pump([&] { return runs[1]->directLinks() == 1 && runs[2]->directLinks() == 1; });
    CHECK(runs[0]->directLinks() == 0);
    for (const auto& run : runs) {
        CHECK(run->confirmedTick() <= run->simulatedTick());
        CHECK(run->simulatedTick() - run->confirmedTick() <= 8);
    }
    // Each machine shows a connection box for every player but its own, in seat order.
    const auto names = [&](usize peer) {
        std::vector<std::string> result;
        for (const auto& row : runs[peer]->links()) {
            result.push_back(row.name);
        }
        return result;
    };
    using Names = std::vector<std::string>;
    CHECK(names(0) == Names{"GUEST1", "GUEST2"});
    CHECK(names(1) == Names{"HOST", "LOCAL", "GUEST2"});
    CHECK(names(2) == Names{"HOST", "LOCAL", "GUEST1"});
    for (const auto& run : runs) {
        CHECK(run->linksInset() > 0);
    }
    // The host's canonical second seat is not its physical device 1.
    CHECK_FALSE(runs[0]->pause(1));
    CHECK_FALSE(runs[1]->pause(0));
    REQUIRE(runs[0]->pause(0));
    std::array<u64, 3> confirmed{};
    for (usize peer = 0; peer < runs.size(); ++peer) {
        confirmed[peer] = runs[peer]->confirmedTick();
    }
    pump([&] {
        for (usize peer = 0; peer < runs.size(); ++peer) {
            if (runs[peer]->confirmedTick() < confirmed[peer] + 90) {
                return false;
            }
        }
        return true;
    });
    CHECK(runs[0]->status().empty());
    CHECK(runs[1]->status().empty());
    CHECK(runs[2]->status().empty());
    runs[0]->resume();
    step();
    CHECK(runs[0]->status().empty());
    // A real provider departure after start drops that guest: both surviving
    // machines say so, keep simulating and never finish or save on its account.
    runs[1]->close();
    active[1] = false;
    const std::string notice = "GUEST1 has disconnected from the session.";
    pump([&] { return runs[0]->status() == notice && runs[2]->status() == notice; });
    for (const usize peer : {usize{0}, usize{2}}) {
        confirmed[peer] = runs[peer]->confirmedTick();
    }
    pump([&] {
        return runs[0]->confirmedTick() >= confirmed[0] + 90 &&
               runs[2]->confirmedTick() >= confirmed[2] + 90 && runs[0]->status().empty() &&
               runs[2]->status().empty();
    });
    CHECK_FALSE(runs[1]->playing());
    // The departed guest's box is gone from both machines left.
    CHECK(names(0) == Names{"GUEST2"});
    CHECK(names(2) == Names{"HOST", "LOCAL"});
    REQUIRE(runs[0]->canInvite());
    active[1] = true;
    connect(1);
    REQUIRE(runs[1]->select(std::array{member(2, 2, "BACK")}));
    const std::string returned = "BACK has joined the session.";
    pump([&] { return runs[0]->status() == returned && runs[2]->status() == returned; });
    pump([&] {
        return runs[1]->playing() && runs[1]->confirmedTick() >= 90 &&
               names(0) == Names{"BACK", "GUEST2"} && names(2) == Names{"HOST", "LOCAL", "BACK"};
    });
    CHECK_FALSE(runs[0]->canInvite());
    CHECK(runs[1]->consoleSeat(2) == 2);
    for (const usize peer : {usize{0}, usize{2}}) {
        CAPTURE(peer);
        CHECK(runs[peer]->playing());
        CHECK(runs[peer]->lobby().page != NetplayMenu::Page::Finished);
    }
    for (usize peer = 0; peer < runs.size(); ++peer) {
        CAPTURE(peer);
        CHECK(stores[peer].autoSaves == 0);
        CHECK(unlocks[peer].masks.empty());
    }
}

TEST_CASE("a guest turned away for different game assets is known as such on both sides",
          "[netplay][online-run][assets][serial]") {
    struct Gateways final : TowerGateways {
        std::array<GatewayWorld, 2> installed{
            {{0, "soundtrack.n64", true}, {1, "soundtrack.dreamcast", true}}};
        std::span<const GatewayWorld> worlds() override { return {}; }
        std::span<const GatewayWorld> onlineWorlds() override { return installed; }
    };
    const auto expansions = GENERATE(false, true);
    Gateways hostWorlds;
    Gateways guestWorlds;
    guestWorlds.installed[1].usable = false;
    REQUIRE(NativeOnlineIdentity::prepareProcessNumeric());
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const GameConfig config;
    StringTable strings;
    LevelCatalog levels;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(levels.load(root));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    test::FakeRenderDevice hostDevice;
    test::FakeRenderDevice guestDevice;
    OnlineRun host;
    OnlineRun guest;
    OnlineRun::Links hostLinks;
    OnlineRun::Links guestLinks;
    if (expansions) {
        hostLinks.gateways = &hostWorlds;
        guestLinks.gateways = &guestWorlds;
    }
    REQUIRE(
        host.openLobby(hostDevice, context, hostLinks, {}, "test", std::string(64, 'a'), 1, true));
    const auto pump = [&](const auto& finished) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!finished() && std::chrono::steady_clock::now() < deadline) {
            host.update({}, {});
            guest.update({}, {});
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE(finished());
    };
    pump([&] { return !host.lobby().invitation.empty(); });
    CHECK_FALSE(host.assetsRefused());
    CHECK(host.consoleExpansions() == (expansions ? 3 : 0));
    CHECK(guest.consoleExpansions() == 0);
    REQUIRE(guest.openLobby(guestDevice, context, guestLinks, host.lobby().invitation, "test",
                            std::string(64, expansions ? 'a' : 'b'), 1, true));
    pump([&] { return guest.lobby().page == NetplayMenu::Page::Finished; });
    CHECK(guest.assetsRefused() == !expansions);
    CHECK(host.assetsRefused() == !expansions);
    const auto* const expected = expansions
                                     ? "Legends Dreamcast: Game assets do not match. Escape exits."
                                     : "Game assets do not match. Escape exits.";
    CHECK(guest.status() == expected);
    CHECK(host.lobby().players == 1);
    CHECK(guest.lobby().page == NetplayMenu::Page::Finished);
    CHECK(host.lobby().page == NetplayMenu::Page::Host);
}

TEST_CASE("a late guest with another text table reads that the compatibility check failed",
          "[netplay][online-run][assets][serial]") {
    REQUIRE(NativeOnlineIdentity::prepareProcessNumeric());
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const GameConfig config;
    StringTable hostStrings;
    LevelCatalog levels;
    REQUIRE(hostStrings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(levels.load(root));
    auto guestStrings = hostStrings;
    const auto changed = test::scratchDirectory("online-run-text");
    writeTextFile(changed / "en.json", R"({"test.guestOnly": "changed"})");
    REQUIRE(guestStrings.layer(changed));
    REQUIRE(guestStrings.digest() != hostStrings.digest());
    GameServices hostContext;
    hostContext.config = &config;
    hostContext.strings = &hostStrings;
    hostContext.levels = &levels;
    hostContext.unpackedRoot = root;
    auto guestContext = hostContext;
    guestContext.strings = &guestStrings;
    test::FakeRenderDevice hostDevice;
    test::FakeRenderDevice guestDevice;
    hostDevice.recordDraws = guestDevice.recordDraws = false;
    OnlineRun host;
    OnlineRun guest;
    REQUIRE(host.openLobby(hostDevice, hostContext, OnlineRun::Links{}, {}, "test",
                           std::string(64, 'a'), 1, true));
    const auto pump = [&](const auto& finished) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!finished() && std::chrono::steady_clock::now() < deadline) {
            host.update(hostInput(host), {});
            guest.update({}, {});
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE(finished());
    };
    pump([&] { return !host.lobby().invitation.empty(); });
    REQUIRE(guest.openLobby(guestDevice, guestContext, OnlineRun::Links{}, host.lobby().invitation,
                            "test", std::string(64, 'a'), 1, true));
    pump([&] { return guest.lobby().connected && host.lobby().players == 2; });
    PartyMember first;
    first.player = 0;
    first.save.name = "HOST";
    first.save.progress().health = 1000;
    REQUIRE(host.select(std::array{first}));
    pump([&] { return host.lobby().canStart; });
    REQUIRE(host.start());
    pump([&] { return guest.lobby().page == NetplayMenu::Page::Finished; });
    CHECK(guest.status() == "Online simulation compatibility check failed. Escape exits.");
    CHECK_FALSE(guest.assetsRefused());
    pump([&] { return host.playing() && host.confirmedTick() >= 90; });
    CHECK(host.lobby().players == 1);
    host.close();
    guest.close();
}

TEST_CASE("a menu host starts at zero lead while an undecided guest quietly catches up",
          "[netplay][online-run][assets][serial]") {
    REQUIRE(NativeOnlineIdentity::prepareProcessNumeric());
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const GameConfig config;
    StringTable strings;
    LevelCatalog levels;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(levels.load(root));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    test::FakeRenderDevice hostDevice;
    test::FakeRenderDevice guestDevice;
    hostDevice.recordDraws = guestDevice.recordDraws = false;
    OnlineRun host;
    OnlineRun guest;
    REQUIRE(host.openLobby(hostDevice, context, OnlineRun::Links{}, {}, "test",
                           std::string(64, 'a'), 1, true));
    const auto pump = [&](const auto& finished) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!finished() && std::chrono::steady_clock::now() < deadline) {
            host.update(hostInput(host), {});
            guest.update({}, {});
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE(finished());
    };
    pump([&] { return !host.lobby().invitation.empty(); });
    REQUIRE(guest.openLobby(guestDevice, context, OnlineRun::Links{}, host.lobby().invitation,
                            "test", std::string(64, 'a'), 1, true));
    pump([&] { return guest.lobby().connected && host.lobby().players == 2; });
    PartyMember first;
    first.player = 0;
    first.save.name = "HOST";
    first.save.progress().health = 1000;
    auto second = first;
    second.player = 2;
    second.save.name = "GUEST";
    second.save.color = 1;
    REQUIRE(host.select(std::array{first}));
    pump([&] { return host.lobby().canStart; });
    CHECK_FALSE(host.startupDelay());
    REQUIRE(host.start());
    pump([&] { return host.playing() && host.confirmedTick() >= 90 && guest.joinProgress(); });
    REQUIRE_FALSE(guest.playing());
    CHECK(guest.status().empty());
    const auto chosen = host.startupDelay();
    REQUIRE(chosen);
    CHECK(chosen->ticks == 0);
    CHECK(host.inputLead() == 0);
    CHECK_FALSE(host.settings({}));
    REQUIRE(guest.select(std::array{second}));
    pump([&] { return host.playing() && guest.playing() && guest.confirmedTick() >= 90; });
    CHECK_FALSE(guest.joinProgress());
    CHECK(host.inputLead() == guest.inputLead());
    CHECK_FALSE(guest.startupDelay());
    host.close();
    guest.close();
}

TEST_CASE("development iroh launcher retains explicit native setup and automatic start",
          "[netplay][online-native-launch][assets][serial]") {
    enum class Arrival { BeforeStart, Travel, MidLevel };
    const auto arrival = GENERATE(Arrival::BeforeStart, Arrival::Travel, Arrival::MidLevel);
    const bool dropIn = arrival != Arrival::BeforeStart;
    CAPTURE(arrival);
    REQUIRE(NativeOnlineIdentity::prepareProcessNumeric());
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const auto directory = test::scratchDirectory("online-native-launch");
    const auto invitation = directory / "invitation.txt";
    const GameConfig config;
    StringTable strings;
    LevelCatalog levels;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(levels.load(root));
    const auto initial = levels.byName("G1");
    REQUIRE(initial);
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    PartyMember first;
    first.player = 0;
    first.save.name = "HOST";
    first.save.progress().health = 1000;
    auto second = first;
    second.player = 2;
    second.save.name = "GUEST";
    second.save.color = 1;
    PlayOptions options;
    options.welcome = false;
    options.yaw = 0.25f;
    auto hostDevice = std::make_unique<test::FakeRenderDevice>();
    auto guestDevice = std::make_unique<test::FakeRenderDevice>();
    hostDevice->recordDraws = guestDevice->recordDraws = false;
    OnlineRun host;
    OnlineRun guest;
    REQUIRE(host.open(*hostDevice, context, OnlineRun::Links{}, "local", {}, "test",
                      std::string(64, 'a'), std::array{first}, *initial, options, true, invitation,
                      dropIn));
    bool joined = false;
    bool travelling = false;
    u64 waitingAt = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    while (std::chrono::steady_clock::now() < deadline) {
        host.update(hostInput(host), {});
        if (!joined && std::filesystem::exists(invitation) &&
            (!dropIn || (host.consoleAllowed() && host.confirmedTick() >= 90))) {
            if (dropIn) {
                REQUIRE(host.inputLead() == 0);
                REQUIRE(host.lobby().players == 1);
            }
            REQUIRE(std::filesystem::file_size(invitation) > 0);
            REQUIRE(guest.open(*guestDevice, context, OnlineRun::Links{}, "local",
                               invitation.string(), "test", std::string(64, 'a'),
                               std::array{second}, *initial, options, true));
            joined = true;
        }
        guest.update({}, {});
        if (dropIn && joined && !travelling &&
            guest.status() == strings.get("netplay.waitingToJoin")) {
            REQUIRE_FALSE(guest.playing());
            if (waitingAt == 0) {
                waitingAt = host.confirmedTick();
            }
            if (arrival == Arrival::Travel && host.confirmedTick() >= waitingAt + 15) {
                REQUIRE(host.consoleCommand(0, "goto G2"));
                travelling = true;
            }
        }
        INFO(host.status());
        INFO(guest.status());
        REQUIRE(host.lobby().page != NetplayMenu::Page::Finished);
        REQUIRE(guest.lobby().page != NetplayMenu::Page::Finished);
        host.render(*hostDevice, Mat4{1}, 640, 448, 1.0 / 60, 1);
        guest.render(*guestDevice, Mat4{1}, 640, 448, 1.0 / 60, 1);
        if (joined && host.playing() && guest.playing() && host.status().empty() &&
            guest.status().empty() && (!dropIn || guest.confirmedTick() >= 90)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(joined);
    if (dropIn) {
        REQUIRE(waitingAt >= 90);
        REQUIRE(travelling == (arrival == Arrival::Travel));
        for (const auto* run : {&host, &guest}) {
            REQUIRE(run->consoleScene());
            REQUIRE(run->consoleScene()->world());
            REQUIRE(run->consoleScene()->world()->ref().name == (travelling ? "G2" : "G1"));
            CHECK(run->confirmedTick() >= 60);
            CHECK(run->consoleScene()->actor(1));
        }
    }
    CHECK(host.playing());
    CHECK(guest.playing());
    CHECK(host.status().empty());
    CHECK(guest.status().empty());
    host.close();
    guest.close();
}

TEST_CASE("the iroh test launcher seats a two-player host's characters and takes both into the "
          "Tower's shop while the guest plays on",
          "[netplay][online-native-launch][tower-shop][assets][serial]") {
    REQUIRE(NativeOnlineIdentity::prepareProcessNumeric());
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const auto directory = test::scratchDirectory("online-native-launch-shop");
    const auto invitation = directory / "invitation.txt";
    const GameConfig config;
    StringTable strings;
    LevelCatalog levels;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(levels.load(root));
    GameServices context;
    context.config = &config;
    context.strings = &strings;
    context.levels = &levels;
    context.unpackedRoot = root;
    const Scenario scenario = Scenario::load(test::dataDirectory().parent_path() /
                                             "tests/scenarios/netplay-tower-shop.json");
    const PartyMember shopper = scenario.partyMembers().at(0);
    auto second = shopper;
    second.player = 1;
    second.save.name = "HOST2";
    second.save.character = classIndexOf("WIZ").value();
    second.save.color = colorIndexOf("YEL").value();
    second.save.progress() = shopper.save.progress();
    auto visitor = shopper;
    visitor.save.name = "GUEST";
    visitor.save.color = colorIndexOf("BLU").value();
    auto hostDevice = std::make_unique<test::FakeRenderDevice>();
    auto guestDevice = std::make_unique<test::FakeRenderDevice>();
    hostDevice->recordDraws = guestDevice->recordDraws = false;
    OnlineRun host;
    OnlineRun guest;
    REQUIRE(host.open(*hostDevice, context, OnlineRun::Links{}, "local", {}, "test",
                      std::string(64, 'a'), std::array{shopper, second}, LevelRef::tower(),
                      scenario.tower, true, invitation));
    bool joined = false;
    const auto step = [&] {
        host.update(hostInput(host), {});
        if (!joined && std::filesystem::exists(invitation)) {
            REQUIRE(guest.open(*guestDevice, context, OnlineRun::Links{}, "local",
                               invitation.string(), "test", std::string(64, 'a'),
                               std::array{visitor}, LevelRef::tower(), scenario.tower, true));
            joined = true;
        }
        guest.update({}, {});
        REQUIRE(host.lobby().page != NetplayMenu::Page::Finished);
        REQUIRE(guest.lobby().page != NetplayMenu::Page::Finished);
        host.render(*hostDevice, Mat4{1}, 640, 448, 1.0 / 60, 1);
        guest.render(*guestDevice, Mat4{1}, 640, 448, 1.0 / 60, 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };
    const auto pump = [&](const auto& finished) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        while (!finished() && std::chrono::steady_clock::now() < deadline) {
            step();
        }
        REQUIRE(finished());
    };
    pump([&] { return joined && host.playing() && guest.playing() && host.canShop(); });
    const auto first = host.consoleSeat(0);
    const auto other = host.consoleSeat(1);
    REQUIRE(first.has_value());
    REQUIRE(other.has_value());
    CHECK(*first != *other);
    const auto guestSeat = guest.consoleSeat(0);
    REQUIRE(guestSeat.has_value());
    CHECK(*guestSeat != *first);
    CHECK(*guestSeat != *other);
    CHECK_FALSE(guest.consoleSeat(1).has_value());
    REQUIRE(host.openShop());
    const auto lanes = host.shopLanes();
    REQUIRE(lanes.size() == 2);
    for (const TowerShopLane& lane : lanes) {
        CHECK(host.consoleSeat(lane.device) == std::optional<u8>{lane.seat});
        CHECK(lane.shops);
    }
    CHECK(host.shopDevices() == 0b11U);
    CHECK(guest.shopLanes().empty());
    CHECK(guest.shopDevices() == 0U);
    const u64 guestTick = guest.simulatedTick();
    pump([&] { return guest.simulatedTick() >= guestTick + 60; });
    CHECK(host.shopLanes().size() == 2);
    CHECK(guest.playing());
    host.close();
    guest.close();
}
} // namespace
