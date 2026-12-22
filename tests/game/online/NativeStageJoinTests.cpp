#include <array>
#include <chrono>
#include <memory>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "FakeGameServices.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/shared/app/LegendsGateways.h"
#include "game/netplay/HostedTrio.h"
#include "game/online/NativeRoom.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/scenes/play/PlayDialogueMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::hosted::Trio;

struct Station {
    test::FakeRenderDevice device;
    GameConfig config;
    GameServices context;
    test::RecordingPartyStore store;
    OnlineParty party;
    std::unique_ptr<NativePlaySetup> setup;
    NativeOnlinePlay play;
    bool follow = false;

    void open(OnlineSession& session) {
        REQUIRE(setup);
        REQUIRE(play.open(device, context, session, party, std::move(setup), {.store = &store}));
    }

    void step(OnlineSession& session, u32 shopStep = 0) {
        if (play.phase() == NativeOnlinePlay::Phase::Closed) {
            session.update(1.0 / 60);
            INFO(session.failureDetail());
            REQUIRE(session.phase() != OnlineSession::Phase::Failed);
            if (follow && session.phase() == OnlineSession::Phase::Waiting &&
                session.nativeContract()) {
                REQUIRE(play.follow(device, context, session, config, {.store = &store}));
            }
            if (session.nativeSetupPending()) {
                setup = test::confirmAgreedSetup(session, config, {}, &test::hosted::offered());
                open(session);
            }
            return;
        }
        SessionInputs::Frame input;
        for (auto& seat : input) {
            seat.movieSkipPressed = play.entryPhase() == OnlineLevelEntry::Phase::Movie;
            if (play.phase() == NativeOnlinePlay::Phase::Shopping) {
                seat.menu.start = shopStep % 60 == 0;
                seat.menu.select = shopStep % 60 == 30;
            } else {
                seat.menu.select = true;
            }
        }
        const auto phase = play.update(input);
        INFO(play.failureDetail());
        REQUIRE(phase != NativeOnlinePlay::Phase::Failed);
        REQUIRE_FALSE(session.match().resyncing());
        if (play.entryVisible()) {
            play.render(device, Mat4{1}, 1280, 720, 1.0 / 60, 1.0f);
        }
    }
};

TEST_CASE("A hosted party admits new players mid-level or during fresh travel",
          "[native-online-play][stage-join][assets]") {
    const u8 mode = GENERATE(as<u8>{}, 4, 5, 1, 2, 3);
    const bool midLevel = mode >= 3;
    const u8 campaign = mode == 4 ? 1 : mode == 5 ? 2 : 0;
    const u8 arriving = midLevel ? 2 : mode;
    CAPTURE(arriving, campaign);
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    StringTable strings;
    LevelCatalog catalog;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(catalog.load(root));
    const std::string_view target = mode == 4 ? "mount1" : mode == 5 ? "levelb1" : "G1";
    if (campaign != 0) {
        const auto worlds = legendsGatewayWorlds(root, {}, std::filesystem::current_path(), true);
        if ((ExpansionStages::mask(worlds) & campaign) == 0) {
            SKIP("Optional campaign is not installed");
        }
    }
    const auto initial = catalog.byName("G1");
    REQUIRE(initial);
    const auto sceneId = NativeOnlinePlay::sceneId(catalog, *initial);
    REQUIRE(sceneId);
    auto trio =
        std::make_unique<Trio>(Trio::SecondGuest::Later, true, arriving, "test", "test-runtime",
                               *sceneId, std::array<u8, 3>{campaign, campaign, campaign});
    const std::array peers{&trio->host, &trio->first, &trio->second};
    auto machines = std::make_unique<std::array<Station, 3>>();
    for (usize index = 0; index < peers.size(); ++index) {
        auto& station = (*machines)[index];
        station.device.recordDraws = false;
        station.config.camera.horizontalFovDegrees = 45.0f + static_cast<f32>(index) * 15.0f;
        station.context.config = &station.config;
        station.context.levels = &catalog;
        station.context.strings = &strings;
        station.context.unpackedRoot = root;
        std::vector<PartyMember> local;
        const usize count = index == 2 ? arriving : 1;
        for (usize device = 0; device < count; ++device) {
            auto member = test::NativeRoom::member(static_cast<s32>(index + device));
            member.player = static_cast<s32>(device);
            member.save.gold = 100 + static_cast<s32>(index + device);
            local.push_back(std::move(member));
        }
        REQUIRE(station.party.select(*peers[index], local));
    }
    trio->pump();
    REQUIRE(trio->host.ready());
    REQUIRE(trio->first.ready());
    trio->pump();
    REQUIRE(trio->host.start());
    for (u32 frame = 0; frame < 60; ++frame) {
        for (usize index = 0; index < 2; ++index) {
            auto& peer = *peers[index];
            auto& station = (*machines)[index];
            peer.update(0);
            if (peer.nativeSetupPending()) {
                station.setup =
                    test::confirmAgreedSetup(peer, station.config, {}, &test::hosted::offered());
            }
        }
        if (trio->host.phase() == OnlineSession::Phase::Active &&
            trio->first.phase() == OnlineSession::Phase::Active) {
            break;
        }
    }
    (*machines)[1].open(trio->first);
    machines->front().open(trio->host);
    const auto step = [&](usize count) {
        for (usize index = 0; index < count; ++index) {
            INFO("station " << index << " epoch " << peers[index]->match().context().epoch);
            (*machines)[index].step(*peers[index]);
        }
    };
    const auto arrive = [&](std::string_view name, usize count) {
        const auto ready = [&] {
            for (usize index = 0; index < count; ++index) {
                const auto& play = (*machines)[index].play;
                if (play.phase() != NativeOnlinePlay::Phase::Playing ||
                    play.scene()->world()->ref().name != name || play.simulatedTick() < 100) {
                    return false;
                }
            }
            return true;
        };
        for (u32 frame = 0; frame < 3600 && !ready(); ++frame) {
            step(count);
        }
        REQUIRE(ready());
    };
    arrive("G1", 2);
    auto& host = trio->host.match();
    if (campaign != 0) {
        REQUIRE(host.requestConsole({0, "goto " + std::string(target)}));
        arrive(target, 2);
    }
    REQUIRE(host.requestConsole({0, "god"}));
    REQUIRE(host.requestConsole({0, "get gold 50"}));
    machines->back().follow = true;
    if (midLevel) {
        for (u32 frame = 0; frame < 2200 && machines->front().play.confirmedTick() < 1800;
             ++frame) {
            step(2);
        }
        REQUIRE(machines->front().play.confirmedTick() >= 1800);
    }
    const auto* original = machines->front().play.scene();
    trio->dialSecond();
    for (u32 frame = 0; frame < 45; ++frame) {
        step(3);
    }
    REQUIRE(trio->host.pendingJoins() == 1);
    REQUIRE(trio->second.phase() == OnlineSession::Phase::Waiting);
    if (midLevel) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
        while (trio->second.phase() == OnlineSession::Phase::Waiting &&
               std::chrono::steady_clock::now() < deadline) {
            step(3);
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        const auto& current = machines->front().play;
        REQUIRE(current.scene());
        const auto* anchor = current.scene()->actor(0);
        REQUIRE(anchor);
        CAPTURE(current.confirmedTick(), trio->second.joinProgress(),
                current.scene()->canRegroup(1), anchor->floorObject(), anchor->floorBase(),
                anchor->position().y, current.scene()->spawning(),
                current.scene()->dialogue().messageActive());
        REQUIRE(trio->second.phase() == OnlineSession::Phase::Active);
        arrive(target, 3);
        REQUIRE(host.context().transition == MatchTransition::Regroup);
        CHECK(machines->front().play.scene() == original);
        for (usize index = 0; index < peers.size(); ++index) {
            const auto& station = (*machines)[index];
            const auto* scene = station.play.scene();
            REQUIRE(scene->actor(0));
            CHECK(scene->actor(0)->save().gold >= 150);
            for (const s32 seat : {2, 3}) {
                REQUIRE(scene->actor(seat));
                CHECK(scene->actor(seat)->save().gold == 100 + seat);
            }
            CHECK(station.store.autoSaves == 0);
            REQUIRE(peers[index]->match().nativeAgreement());
            CHECK(peers[index]->match().nativeAgreement()->agreedTick() >= 60);
        }
        return;
    }
    REQUIRE(host.requestConsole({0, "goto G2"}));
    arrive("G2", 3);
    for (usize index = 0; index < peers.size(); ++index) {
        const auto& station = (*machines)[index];
        const auto* opening = station.play.stageOpening();
        REQUIRE(opening);
        REQUIRE(opening->members.size() == static_cast<usize>(2 + arriving));
        CHECK(opening->options.consoleCheats[0].god);
        CHECK(opening->members[0].save.gold >= 150);
        for (usize seat = 2; seat < opening->members.size(); ++seat) {
            CHECK(opening->members[seat].save.gold == 100 + static_cast<s32>(seat));
            CHECK(opening->members[seat].player == static_cast<s32>(seat));
            CHECK_FALSE(opening->members[seat].slot);
            CHECK_FALSE(opening->members[seat].resultsCheckpoint);
            CHECK_FALSE(opening->options.consoleCheats[seat].god);
        }
        CHECK(station.store.autoSaves == 0);
        REQUIRE(peers[index]->match().nativeAgreement());
        CHECK(peers[index]->match().nativeAgreement()->agreedTick() >= 60);
    }
    CHECK(trio->second.joiningStage());
    REQUIRE(host.requestConsole({0, "goto G1"}));
    arrive("G1", 3);
    CHECK_FALSE(trio->second.joiningStage());
    CHECK(machines->back().play.scene()->actor(2)->save().gold == 102);
    CHECK(machines->back().party.localMembers().front().slot == 22);
}

TEST_CASE("A solo host admits the first guest at the Tower entry or return after the shop",
          "[native-online-play][stage-join][host-alone][assets]") {
    const bool shop = GENERATE(false, true);
    CAPTURE(shop);
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    StringTable strings;
    LevelCatalog catalog;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName(shop ? "G1" : "L1");
    REQUIRE(level);
    const auto scene = NativeOnlinePlay::sceneId(catalog, *level);
    REQUIRE(scene);
    auto trio = std::make_unique<Trio>(Trio::SecondGuest::HostAlone, true, 1, "test",
                                       "test-runtime", *scene);
    auto host = std::make_unique<Station>();
    auto guest = std::make_unique<Station>();
    auto& live = trio->host;
    auto& waiting = trio->second;
    for (auto* station : {host.get(), guest.get()}) {
        station->device.recordDraws = false;
        station->context.config = &station->config;
        station->context.levels = &catalog;
        station->context.strings = &strings;
        station->context.unpackedRoot = root;
        const bool first = station == host.get();
        auto member = test::NativeRoom::member(0);
        member.save.gold = first ? 321 : 444;
        REQUIRE(station->party.select(first ? live : waiting, std::array{member}));
    }
    trio->pump();
    REQUIRE(live.ready());
    trio->pump();
    REQUIRE(live.start());
    for (u32 frame = 0; frame < 60 && live.phase() != OnlineSession::Phase::Active; ++frame) {
        live.update(0);
        if (live.nativeSetupPending()) {
            host->setup =
                test::confirmAgreedSetup(live, host->config, {}, &test::hosted::offered());
        }
    }
    host->open(live);
    for (u32 frame = 0; frame < 3600 && host->play.simulatedTick() < 250; ++frame) {
        host->step(live);
    }
    REQUIRE(host->play.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(host->play.scene()->participants().size() == 1);
    trio->dialSecond();
    for (u32 frame = 0; frame < 45; ++frame) {
        host->step(live);
        guest->step(waiting);
    }
    REQUIRE(live.pendingJoins() == 1);
    REQUIRE(waiting.phase() == OnlineSession::Phase::Waiting);
    const auto& portals = host->play.scene()->portals();
    const std::string_view target = shop ? "G2" : "G1";
    usize index = 0;
    while (index < portals.size() && (!portals.portal(index).destination ||
                                      portals.portal(index).destination->name != target ||
                                      portals.portal(index).shut || portals.portal(index).secret)) {
        ++index;
    }
    REQUIRE(index < portals.size());
    const auto position = portals.portal(index).position;
    const auto origin = live.match().context().epoch;
    for (u32 frame = 0; frame < 1800 && live.match().context().epoch == origin; ++frame) {
        test::NativeRoom::mutableActor(host->play, 0).place(position);
        host->step(live);
        guest->step(waiting);
    }
    REQUIRE(live.match().context().epoch == origin + 1);
    if (shop) {
        REQUIRE(live.match().context().transition == MatchTransition::Shop);
        bool visited = false;
        for (u32 frame = 0; frame < 3600 && live.match().context().epoch == origin + 1; ++frame) {
            REQUIRE(waiting.phase() == OnlineSession::Phase::Waiting);
            if (host->play.phase() == NativeOnlinePlay::Phase::Shopping) {
                REQUIRE(host->play.shopScene());
                REQUIRE(host->play.shopScene()->session().lanes().size() == 1);
                visited = true;
            }
            host->step(live, frame);
            guest->step(waiting);
        }
        REQUIRE(visited);
        REQUIRE(live.match().context().epoch == origin + 2);
    }
    REQUIRE(live.match().context().transition == MatchTransition::Travel);
    for (u32 frame = 0; frame < 3600 && guest->play.simulatedTick() < 150; ++frame) {
        host->step(live);
        guest->step(waiting);
    }
    REQUIRE(waiting.joiningStage());
    for (auto* station : {host.get(), guest.get()}) {
        REQUIRE(station->play.phase() == NativeOnlinePlay::Phase::Playing);
        REQUIRE(station->play.scene()->participants().size() == 2);
        CHECK(station->play.scene()->world()->ref().name == (shop ? "L1" : "G1"));
        REQUIRE(station->play.scene()->actor(1));
        CHECK(station->play.scene()->actor(1)->save().gold == 444);
    }
    CHECK(host->store.autoSaves == (shop ? 1U : 0U));
    CHECK(guest->store.autoSaves == 0);
    REQUIRE(live.match().nativeAgreement());
    CHECK(live.match().nativeAgreement()->agreedTick() >= 120);
}
}
