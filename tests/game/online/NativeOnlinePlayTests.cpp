#include <algorithm>
#include <chrono>
#include <memory>
#include <string_view>

#include "engine/platform/Input.h"

#include "FakeHudStyles.h"
#include "FakeRenderDevice.h"
#include "NativeOnlinePlayFixture.h"
#include "TestSupport.h"
#include "game/level/LevelCatalog.h"
#include "game/netplay/OnlinePair.h"
#include "game/netplay/OnlineParty.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativeRoom.h"
#include "game/players/PlayerActor.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/scenes/NativeDigestProfileSupport.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace {
TEST_CASE("native online bootstrap opens canonical sparse fresh parties on both peers",
          "[native-online-play][native-bootstrap][assets]") {
    auto pair = std::make_unique<NativePair>();
    CHECK(pair->host.scene() != pair->guest.scene());
    CHECK(pair->host.scene()->world() != pair->guest.scene()->world());
    CHECK(pair->host.scene()->world()->ref().isTower());
    CHECK(pair->guest.scene()->world()->ref().isTower());
    for (const auto* play : {&pair->host, &pair->guest}) {
        REQUIRE(play->scene()->roster().size() == 2);
        CHECK_FALSE(play->scene()->actor(0));
        CHECK_FALSE(play->scene()->actor(2));
        for (const auto& member : play->scene()->participants()) {
            CHECK(std::ranges::find(kSeats, member.actor.player()) != kSeats.end());
            CHECK_FALSE(member.slot);
            CHECK(member.life == PlayerLife::Standing);
            CHECK(member.actor.save().health() > 0);
            CHECK(member.actor.save().classUnlock == 0);
            CHECK(member.actor.save().moviesSeen.empty());
            CHECK(member.actor.save()
                      .classes[static_cast<usize>(member.actor.save().character + 2)]
                      .experience == 0);
        }
    }
    CHECK(pair->hostParty.localMembers()[0].slot == 22);
    CHECK(pair->guestParty.localMembers()[0].slot == 20);
    CHECK(pair->hostParty.localMembers()[0].save.classUnlock == 0xFFFF);
    CHECK(pair->guestParty.localMembers()[0].save.classUnlock == 0xFFFF);

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* host = const_cast<PlayScene*>(pair->host.scene());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* guest = const_cast<PlayScene*>(pair->guest.scene());
    std::map<u64, PlayScene::NativeDigestProfile> first;
    std::map<u64, PlayScene::NativeDigestProfile> second;
    u32 compared = 0;
    const auto observe = [&](NativeOnlinePlay& play, PlayScene& scene,
                             std::map<u64, PlayScene::NativeDigestProfile>& samples) {
        if (play.simulatedTick() > 0 && play.simulatedTick() % 30 == 0 &&
            !samples.contains(play.simulatedTick())) {
            PlayScene::NativeDigestProfile state;
            REQUIRE(scene.nativeAgreementDigest(&state));
            samples.emplace(play.simulatedTick(), std::move(state));
        }
    };
    for (u32 frame = 0; frame < 240; ++frame) {
        REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
        observe(pair->host, *host, first);
        REQUIRE(pair->guest.update({}) != NativeOnlinePlay::Phase::Failed);
        pair->draw(pair->guest, pair->guestDevice, 0.25f);
        pair->draw(pair->guest, pair->guestDevice, 0.75f);
        observe(pair->guest, *guest, second);
    }
    for (const auto& [tick, state] : first) {
        if (const auto found = second.find(tick); found != second.end()) {
            CAPTURE(tick);
            CHECK(test::firstDivergence(state, found->second).empty());
            ++compared;
        }
    }
    CHECK(compared >= 6);
}

TEST_CASE("peers drawing different HUD looks agree on every digest",
          "[native-online-play][hud-style][assets]") {
    auto pair =
        std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, 1, false, true);

    REQUIRE(pair->guestLooks.opened == std::vector{std::string{kGuestLook}});
    REQUIRE(pair->guestLooks.parties.size() == 1);
    std::vector<s32> drawnFor;
    for (const HudMember& member : pair->guestLooks.parties.front()) {
        drawnFor.push_back(member.seat);
    }
    CHECK(drawnFor == std::vector<s32>(kSeats.begin(), kSeats.end()));

    pair->settle();

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* host = const_cast<PlayScene*>(pair->host.scene());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* guest = const_cast<PlayScene*>(pair->guest.scene());
    std::map<u64, PlayScene::NativeDigestProfile> first;
    std::map<u64, PlayScene::NativeDigestProfile> second;
    const auto observe = [&](NativeOnlinePlay& play, PlayScene& scene,
                             std::map<u64, PlayScene::NativeDigestProfile>& samples) {
        if (play.simulatedTick() > 0 && play.simulatedTick() % 30 == 0 &&
            !samples.contains(play.simulatedTick())) {
            PlayScene::NativeDigestProfile state;
            REQUIRE(scene.nativeAgreementDigest(&state));
            samples.emplace(play.simulatedTick(), std::move(state));
        }
    };

    for (u32 frame = 0; frame < 240; ++frame) {
        SessionInputs::Frame pressing;
        if (frame % 20 == 0) {
            SelectorInput& selector = pressing[kGuestDevice].selector;
            const u32 turn = frame / 20 % 3;
            selector.down = turn == 0;
            selector.left = turn == 1;
            selector.right = turn == 2;
        }
        REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
        pair->draw(pair->host, pair->hostDevice);
        observe(pair->host, *host, first);
        REQUIRE(pair->guest.update(pressing) != NativeOnlinePlay::Phase::Failed);
        pair->draw(pair->guest, pair->guestDevice, 0.25f);
        pair->draw(pair->guest, pair->guestDevice, 0.75f);
        observe(pair->guest, *guest, second);
    }
    REQUIRE(pair->host.scene() == host);
    REQUIRE(pair->guest.scene() == guest);
    u32 compared = 0;
    for (const auto& [tick, state] : first) {
        if (const auto found = second.find(tick); found != second.end()) {
            CAPTURE(tick);
            CHECK(test::firstDivergence(state, found->second).empty());
            ++compared;
        }
    }
    CHECK(compared >= 6);
    const test::FakeHudRecord& record = pair->guestLooks.record;
    CHECK(record.count(kGuestLook, test::FakeHudPart::Status) > 0);
    CHECK(record.count(kGuestLook, test::FakeHudPart::Browse) > 0);
    CHECK(pair->guestLooks.opened.size() == 1);
}

TEST_CASE("an online game's scenes read a copy of the agreed setup that follows this machine's "
          "own settings alone",
          "[native-online-play][live-settings][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    const auto opensAsAgreed = [](const NativeOnlinePlay& play, const OnlineSession& session) {
        REQUIRE(play.setup());
        CHECK(play.setup()->digest() == session.confirmedNativeSetup());

        CHECK(play.presentedConfig().toJson() == play.setup()->config().toJson());
    };
    opensAsAgreed(pair->host, pair->hostSession);
    opensAsAgreed(pair->guest, pair->guestSession);
    const std::string agreed = pair->host.setup()->config().toJson();
    const std::string digest = pair->host.setup()->digest();
    const std::string guestShown = pair->guest.presentedConfig().toJson();
    constexpr auto kHostSlot = static_cast<usize>(kHostDevice);

    GameConfig saved = pair->hostConfig;
    saved.display.hudStyle = "fake";
    saved.camera.compass = true;
    saved.combat.enemyHealthBars = false;
    saved.audio.soundtracks[std::string{kDarkLegacySoundtrack}] = "fake";
    saved.controls[kHostSlot].customized = true;
    saved.controls[kHostSlot].menu.padShopSell = {PadButton::LeftBumper};
    saved.difficulty.level = "hard";
    saved.multiplayer.soloCamera = true;
    saved.combat.autoMelee = true;
    saved.text.language = "de";
    pair->host.followSettings(saved);
    const GameConfig& shown = pair->host.presentedConfig();
    CHECK(shown.display.hudStyle == "fake");
    CHECK(shown.camera.compass);
    CHECK_FALSE(shown.combat.enemyHealthBars);
    CHECK(shown.audio.soundtrackFor(kDarkLegacySoundtrack) == "fake");
    CHECK(shown.controls[kHostSlot].menu.padShopSell == std::vector{PadButton::LeftBumper});
    const GameConfig& setup = pair->host.setup()->config();
    CHECK(shown.difficulty.level == setup.difficulty.level);
    CHECK(shown.multiplayer.soloCamera == setup.multiplayer.soloCamera);
    CHECK(shown.combat.autoMelee == setup.combat.autoMelee);
    CHECK(shown.text.language == setup.text.language);
    CHECK(shown.timing.tickRate == setup.timing.tickRate);

    CHECK(pair->host.setup()->config().toJson() == agreed);
    CHECK(pair->host.setup()->digest() == digest);
    CHECK(pair->guest.presentedConfig().toJson() == guestShown);
}

TEST_CASE("a player's soundtrack and HUD look reach their own machine's scene before its next "
          "ticks while the machines go on agreeing",
          "[native-online-play][live-settings][assets]") {
    (void)test::assetOrSkip("STREAMS/TOWN1.ads");
    PlayOptions options;
    options.welcome = false;
    auto pair = std::make_unique<NativePair>(options, "", false, "G1", true, 1, false, true, true);
    pair->settle();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* host = const_cast<PlayScene*>(pair->host.scene());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* guest = const_cast<PlayScene*>(pair->guest.scene());

    REQUIRE(pair->hostSounds.isPlaying(host->music()));
    REQUIRE(pair->guestSounds.isPlaying(guest->music()));
    REQUIRE(host->soundscape().soundtrackHeard().empty());
    REQUIRE(guest->soundscape().soundtrackHeard().empty());
    REQUIRE(pair->guestLooks.opened == std::vector{std::string{kGuestLook}});
    const std::string hostShown = pair->host.presentedConfig().toJson();
    const u32 hostWaits = pair->hostDevice.idleWaits;

    GameConfig saved = pair->guestConfig;
    saved.audio.soundtracks[std::string{kDarkLegacySoundtrack}] = std::string{kFakeSoundtrack};
    saved.display.hudStyle = std::string{kDarkLegacyHudStyle};
    saved.camera.compass = true;
    saved.combat.enemyHealthBars = false;
    pair->guest.followSettings(saved);
    CHECK(guest->soundscape().soundtrackHeard().empty());
    CHECK(pair->guestLooks.record.departures == 0);
    const u32 waits = pair->guestDevice.idleWaits;
    REQUIRE(pair->guest.update({}) != NativeOnlinePlay::Phase::Failed);

    CHECK(guest->soundscape().soundtrackHeard() == kFakeSoundtrack);
    CHECK(pair->guestDevice.idleWaits == waits + 1);
    CHECK(pair->guestLooks.record.departures == 1);
    CHECK(pair->guest.presentedConfig().camera.compass);
    CHECK_FALSE(pair->guest.presentedConfig().combat.enemyHealthBars);

    CHECK(pair->guest.setup()->config().display.hudStyle == kGuestLook);
    CHECK(pair->guest.setup()->digest() == pair->guestSession.confirmedNativeSetup());

    REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
    CHECK(host->soundscape().soundtrackHeard().empty());
    CHECK(pair->hostDevice.idleWaits == hostWaits);
    CHECK(pair->host.presentedConfig().toJson() == hostShown);

    std::map<u64, PlayScene::NativeDigestProfile> first;
    std::map<u64, PlayScene::NativeDigestProfile> second;
    const auto observe = [&](NativeOnlinePlay& play, PlayScene& scene,
                             std::map<u64, PlayScene::NativeDigestProfile>& samples) {
        REQUIRE(play.phase() == NativeOnlinePlay::Phase::Playing);
        if (play.simulatedTick() > 0 && play.simulatedTick() % 30 == 0 &&
            !samples.contains(play.simulatedTick())) {
            PlayScene::NativeDigestProfile state;
            REQUIRE(scene.nativeAgreementDigest(&state));
            samples.emplace(play.simulatedTick(), std::move(state));
        }
    };
    for (u32 frame = 0; frame < 240; ++frame) {
        if (frame == 120) {

            saved.display.hudStyle = std::string{kGuestLook};
            pair->guest.followSettings(saved);
        }
        REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
        pair->draw(pair->host, pair->hostDevice);
        observe(pair->host, *host, first);
        REQUIRE(pair->guest.update({}) != NativeOnlinePlay::Phase::Failed);
        pair->draw(pair->guest, pair->guestDevice, 0.5f);
        observe(pair->guest, *guest, second);
    }
    REQUIRE(pair->host.scene() == host);
    REQUIRE(pair->guest.scene() == guest);
    u32 compared = 0;
    for (const auto& [tick, state] : first) {
        if (const auto found = second.find(tick); found != second.end()) {
            CAPTURE(tick);
            CHECK(test::firstDivergence(state, found->second).empty());
            ++compared;
        }
    }
    CHECK(compared >= 6);
    CHECK(pair->guestLooks.opened == std::vector{std::string{kGuestLook}, std::string{kGuestLook}});
    CHECK(pair->guestLooks.record.count(kGuestLook, test::FakeHudPart::Status) > 0);
    CHECK(pair->guestDevice.idleWaits == waits + 2);
    CHECK(pair->hostDevice.idleWaits == hostWaits);
    CHECK(guest->soundscape().soundtrackHeard() == kFakeSoundtrack);
    CHECK(host->soundscape().soundtrackHeard().empty());
}

TEST_CASE("controls a player changes during an online game are the ones the online shop reads",
          "[native-online-play][online-shop][live-settings][assets]") {
    PlayOptions options;
    options.welcome = false;
    auto pair = std::make_unique<NativePair>(options, "", false, "G1");
    pair->settle();
    pair->synchronize();

    GameConfig saved = pair->hostConfig;
    PlayerControlConfig& own = saved.controls[static_cast<usize>(kHostDevice)];
    own.customized = true;
    own.menu.padShopSell = {PadButton::LeftBumper};
    pair->host.followSettings(saved);
    for (u32 frame = 0; frame < 1800 && (pair->host.phase() != NativeOnlinePlay::Phase::Shopping ||
                                         pair->guest.phase() != NativeOnlinePlay::Phase::Shopping);
         ++frame) {
        for (NativeOnlinePlay* play : {&pair->host, &pair->guest}) {
            if (play->scene() && play->scene()->world()->ref().name == "G1") {
                pair->placeOnPortal(*play);
            }
        }
        pair->step();
    }
    REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Shopping);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Shopping);

    const auto phaseOf = [](const NativeOnlinePlay& play, s32 seat) {
        const auto& lanes = play.shopScene()->session().lanes();
        const auto found =
            std::ranges::find(lanes, seat, [](const ShopLane& lane) { return lane.member.player; });
        REQUIRE(found != lanes.end());
        return found->phase;
    };
    const s32 hostSeat = kSeats[0];
    const s32 guestSeat = kSeats[1];
    for (u32 frame = 0; frame < 3600 && (phaseOf(pair->host, hostSeat) != ShopPhase::Shopping ||
                                         phaseOf(pair->guest, guestSeat) != ShopPhase::Shopping);
         ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].menu.select =
            frame % 10 == 0 && phaseOf(pair->host, hostSeat) != ShopPhase::Shopping;
        second[kGuestDevice].menu.select =
            frame % 10 == 0 && phaseOf(pair->guest, guestSeat) != ShopPhase::Shopping;
        pair->step(first, second);
    }
    REQUIRE(phaseOf(pair->host, hostSeat) == ShopPhase::Shopping);
    REQUIRE(phaseOf(pair->guest, guestSeat) == ShopPhase::Shopping);

    const auto sells = [](const NativeOnlinePlay& play, s32 seat, s32 device, PadButton button) {
        Input pads;
        PadSnapshot pad;
        pad.connected = true;
        pad.buttons[static_cast<usize>(button)] = true;
        pads.setPad(device, pad);
        MenuInput press;
        press.devices = &pads;
        return play.shopScene()->captureLocalInput(seat, press, device).back;
    };
    CHECK(sells(pair->host, hostSeat, kHostDevice, PadButton::LeftBumper));
    CHECK_FALSE(sells(pair->host, hostSeat, kHostDevice, PadButton::X));

    CHECK(sells(pair->guest, guestSeat, kGuestDevice, PadButton::X));
    CHECK_FALSE(sells(pair->guest, guestSeat, kGuestDevice, PadButton::LeftBumper));
}

TEST_CASE("a guest catching up the shop hears only its newest steps' menu cues",
          "[native-online-play][native-shop]") {
    CHECK(NativeOnlinePlay::shopCuesHeard(true, 1000));
    CHECK(NativeOnlinePlay::shopCuesHeard(false, 0));
    CHECK(NativeOnlinePlay::shopCuesHeard(false, NativeOnlinePlay::kHeardShopSteps - 1));
    CHECK_FALSE(NativeOnlinePlay::shopCuesHeard(false, NativeOnlinePlay::kHeardShopSteps));
}

TEST_CASE("a guest gone quiet is dropped by the host and its character leaves the party",
          "[native-online-play][native-rollback-online][drop][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", true);
    pair->settle();
    pair->synchronize();
    SessionInputs::Frame first;
    SessionInputs::Frame second;
    first[kHostDevice].move = {{1, 0}, 0.5f};
    second[kGuestDevice].move = {{-1, 0}, 0.5f};
    for (u32 frame = 0; frame < 30; ++frame) {
        pair->step(first, second);
    }

    pair->guestWire.silent = true;

    REQUIRE(pair->host.update(first) != NativeOnlinePlay::Phase::Failed);
    const auto silentSince = MatchSession::Clock::now();
    for (u32 frame = 0; frame < 40; ++frame) {
        REQUIRE(pair->host.update(first) != NativeOnlinePlay::Phase::Failed);
        REQUIRE(pair->guest.update(second) != NativeOnlinePlay::Phase::Failed);
    }
    CHECK(pair->host.rollbackStatistics().stalls > 0);

    const auto now = MatchSession::Clock::now();
    CHECK(pair->hostSession.match().quietSeconds(now) >=
          std::chrono::duration<f64>(now - silentSince).count());
    REQUIRE(pair->hostSession.match().quietPeers(MatchSession::kQuietAfter,
                                                 silentSince + std::chrono::seconds{1}) ==
            std::vector<u8>{2});
    REQUIRE(pair->hostSession.match().drop(2));
    const u64 before = pair->host.simulatedTick();
    for (u32 frame = 0; frame < 150; ++frame) {
        REQUIRE(pair->host.update(first) != NativeOnlinePlay::Phase::Failed);
        pair->guest.update(second);
    }
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->host.simulatedTick() > before + 100);
    CHECK(pair->host.confirmedTick() > before + 90);
    CHECK(pair->hostSession.match().quietPeers().empty());
    const auto* actor = pair->host.scene()->actor(kSeats[1]);
    REQUIRE(actor != nullptr);
    CHECK_FALSE(actor->moving());
    REQUIRE(pair->host.scene()->runtime(kSeats[1]) != nullptr);
    CHECK(pair->host.scene()->runtime(kSeats[1])->life == PlayerLife::InTower);
    CHECK(pair->host.scene()->runtime(kSeats[1])->departed);
    REQUIRE(pair->host.scene()->party().size() == 1);
    CHECK(pair->hostSession.match().context().owners[kSeats[1]] == 2);
    CHECK(pair->hostSession.match().activeOwners()[kSeats[1]] == 0);
    CHECK(pair->host.scene()->actor(kSeats[0])->moving());
    CHECK(pair->guestSession.match().phase() == MatchSession::Phase::Stopped);
    CHECK(pair->guestSession.match().stopReason() == MatchStop::Left);
}

TEST_CASE("the remaining player leaves the tower once its guest is dropped",
          "[native-online-play][native-rollback-online][drop][native-travel][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false);
    pair->settle();
    pair->synchronize();
    const auto before = pair->hostSession.match().context().epoch;
    REQUIRE(pair->host.scene());
    const auto& exits = pair->host.scene()->portals();
    usize index = 0;
    while (index < exits.size() &&
           (!exits.portal(index).destination || exits.portal(index).destination->name != "G1")) {
        ++index;
    }
    REQUIRE(index < exits.size());
    REQUIRE_FALSE(exits.portal(index).shut);
    const Vec3 spot = exits.portal(index).position;

    pair->hostWire.events.push_back({PacketTransport::EventType::Disconnected, 1, {}, {}});
    for (u32 frame = 0; frame < 900 && pair->hostSession.match().context().epoch == before;
         ++frame) {

        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<PlayerActor*>(pair->host.scene()->actor(kSeats[0]))->place(spot);
        REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
    }
    CHECK_FALSE(pair->hostSession.match().dropped(2));
    REQUIRE(pair->hostSession.match().context().epoch == before + 1);
    CHECK(pair->hostSession.match().context().transition == MatchTransition::Travel);
    CHECK(pair->hostSession.match().context().owners[kSeats[1]] == 0);
    CHECK(pair->hostSession.match().context().grants[kSeats[1]] == 0);
    REQUIRE(pair->hostSession.match().travelParty());
    CHECK_FALSE(pair->hostSession.match().travelParty()->at(kSeats[1]));

    REQUIRE(pair->host.scene());
    const auto* dropped = pair->host.scene()->runtime(kSeats[1]);
    REQUIRE(dropped != nullptr);
    CHECK(dropped->life == PlayerLife::InTower);
    CHECK(dropped->departed);
    const auto party = pair->host.scene()->party();
    const auto member = std::ranges::find(party, static_cast<s32>(kSeats[1]), &PartyMember::player);
    CHECK(member == party.end());
}

class SilentGuest {
public:
    explicit SilentGuest(test::NativeRoom& room)
        : m_room(room), m_machine(std::move(room.machines.back())) {
        room.machines.pop_back();
    }
    ~SilentGuest() { m_room.machines.push_back(std::move(m_machine)); }
    SilentGuest(const SilentGuest&) = delete;
    SilentGuest& operator=(const SilentGuest&) = delete;

private:
    test::NativeRoom& m_room;
    std::unique_ptr<test::NativeRoom::Machine> m_machine;
};

void verifyRemainingPeers(test::NativeRoom& room, bool resumed) {
    for (u32 frame = 0; frame < 120; ++frame) {
        room.stepMoving();
    }
    CHECK(room.resyncFrames == 0);
    for (auto& machine : room.machines) {
        const auto& match = machine->session.match();
        CHECK(match.context().owners == MatchOwners{1, 2, 0, 0});
        CHECK_FALSE(match.dropped(3));
        REQUIRE(match.travelParty());
        CHECK_FALSE(match.travelParty()->at(2));
        REQUIRE(match.nativeAgreement());
        CHECK(match.nativeAgreement()->agreedTick() >= 60);
        const auto* scene = machine->play.scene();
        REQUIRE(scene);
        CHECK(scene->party().size() == 2);
        if (resumed) {
            REQUIRE(scene->runtime(2));
            CHECK(scene->runtime(2)->departed);
            REQUIRE(machine->play.stageReturn());
            CHECK(machine->play.stageReturn()->members.size() == 2);
            CHECK_FALSE(machine->play.stageReturn()->cheats[2].god);
        } else {
            CHECK_FALSE(scene->runtime(2));
            REQUIRE(machine->play.stageOpening());
            CHECK(machine->play.stageOpening()->members.size() == 2);
        }
    }
}

TEST_CASE("secret parent repair replays departures before and during the challenge",
          "[native-online-play][native-secret][journal][drop][assets]") {
    test::NativeRoom room({.machines = 3, .initialLevel = "G1"});
    const auto travel = [&](std::string_view command, std::string_view stage) {
        const auto before = room.epoch();
        REQUIRE(room.hostMatch().requestConsole({0, std::string{command}}));
        for (u32 frame = 0; frame < 1800 && room.epoch() == before; ++frame) {
            room.step();
        }
        REQUIRE(room.epoch() > before);
        room.arrive(stage);
    };
    const bool during = GENERATE(false, true);
    CAPTURE(during);
    const auto* parent = room.host().play.scene();
    if (during) {
        travel("goto S4", "S4");
    }
    REQUIRE(room.hostMatch().setConsolePermissions(true));
    for (u32 frame = 0; frame < 30; ++frame) {
        room.step();
    }
    REQUIRE(room.machines.back()->session.match().requestConsole({2, "god"}));
    for (u32 frame = 0; frame < 30; ++frame) {
        room.step();
    }
    REQUIRE(room.host().play.scene()->cheats(2).god);
    REQUIRE(room.hostMatch().drop(3));
    const SilentGuest silent(room);
    if (!during) {
        for (u32 frame = 0; frame < 90; ++frame) {
            room.stepMoving();
        }
        REQUIRE(room.host().play.scene()->runtime(2));
        REQUIRE(room.host().play.scene()->runtime(2)->departed);
        travel("goto S4", "S4");
    }
    travel("goto G1", "G1");
    REQUIRE(parent == room.host().play.scene());
    verifyRemainingPeers(room, true);
    room.synchronize();
    auto& survivor = *room.machines.back();
    const auto* resumed = survivor.play.scene();
    ++test::NativeRoom::mutableActor(survivor.play, 0).save().gold;
    for (u32 frame = 0; frame < 900; ++frame) {
        room.step();
        if (room.resyncFrames > 0 && !room.hostMatch().resyncing() &&
            !survivor.session.match().resyncing()) {
            break;
        }
    }
    REQUIRE(room.resyncFrames > 0);
    REQUIRE_FALSE(room.hostMatch().resyncing());
    REQUIRE_FALSE(survivor.session.match().resyncing());
    REQUIRE(survivor.play.scene() != resumed);
    for (u32 frame = 0; frame < 90; ++frame) {
        room.step();
    }
    REQUIRE(survivor.play.scene()->runtime(2));
    CHECK(survivor.play.scene()->runtime(2)->departed);
    CHECK(survivor.play.scene()->party().size() == 2);
    CHECK(survivor.play.scene()->actor(0)->save().gold ==
          room.host().play.scene()->actor(0)->save().gold);
    CHECK_FALSE(survivor.play.scene()->cheats(2).god);
    CHECK_FALSE(survivor.session.match().resyncing());
}

TEST_CASE("a dropped results lane disappears without blocking the surviving players' shop",
          "[native-online-play][native-shop][drop][assets]") {
    const bool inShop = GENERATE(false, true);
    CAPTURE(inShop);
    test::NativeRoom room({.machines = 3, .initialLevel = "G1"});
    std::optional<SilentGuest> silent;
    const auto drop = [&] {
        REQUIRE(room.hostMatch().drop(3));
        silent.emplace(room);
        for (u32 tick = 0; tick < 30; ++tick) {
            room.step();
        }
    };
    if (!inShop) {
        drop();
    }
    const auto& portals = room.host().play.scene()->portals();
    usize index = 0;
    while (index < portals.size() && (portals.portal(index).secret || portals.portal(index).shut ||
                                      !portals.portal(index).destination)) {
        ++index;
    }
    REQUIRE(index < portals.size());
    const auto position = portals.portal(index).position;
    for (u32 frame = 0;
         frame < 1800 && room.host().play.phase() != NativeOnlinePlay::Phase::Shopping; ++frame) {
        if (room.hostMatch().context().transition == MatchTransition::Start) {
            room.placeEveryone(position);
        }
        room.step();
    }
    REQUIRE(room.host().play.phase() == NativeOnlinePlay::Phase::Shopping);
    REQUIRE(room.host().play.shopScene());
    REQUIRE(room.host().play.shopScene()->session().lanes().size() == room.machines.size());
    if (inShop) {
        drop();
    }
    for (const auto& machine : room.machines) {
        REQUIRE(machine->play.shopScene());
        const auto& shop = machine->play.shopScene()->session();
        CHECK(shop.lanes().size() == 2);
        CHECK(shop.party().size() == 2);
    }
    const auto before = room.epoch();
    for (u32 frame = 0; frame < 3600 && room.epoch() == before; ++frame) {
        std::array<SessionInputs::Frame, 2> devices{};
        for (auto& device : devices) {
            device[test::NativeRoom::kDevice].menu.start = frame % 60 == 0;
            device[test::NativeRoom::kDevice].menu.select = frame % 60 == 30;
        }
        room.step(devices);
    }
    REQUIRE(room.epoch() > before);
    room.arrive("L1");
    verifyRemainingPeers(room, false);
}

TEST_CASE(
    "a guest whose simulation diverges rebuilds from the host's journal and the match goes on",
    "[native-online-play][native-rollback-online][journal][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", true);
    pair->settle();
    pair->synchronize();
    for (u32 frame = 0; frame < 270; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].move = {{1, 0}, 0.5f};
        second[kGuestDevice].move = {{-1, 0}, 0.5f};
        pair->step(first, second);
    }
    REQUIRE(pair->host.rollbackStatistics().nativeTicks > 0);

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* actor = const_cast<PlayerActor*>(pair->guest.scene()->actor(kSeats[1]));
    REQUIRE(actor != nullptr);
    actor->place(actor->position() + Vec3{30, 0, 0});
    bool ordered = false;
    u32 rebuiltAt = 0;
    u64 orderedTick = 0;
    u64 repaired = 0;
    u32 slices = 0;
    const auto* old = pair->guest.scene();
    for (u32 frame = 0; frame < 600 && rebuiltAt == 0; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].move = {{frame % 40 < 20 ? 1.0f : -1.0f, 0}, 0.5f};
        second[kGuestDevice].move = {{frame % 30 < 15 ? -1.0f : 1.0f, 0}, 0.5f};
        pair->step(first, second);
        if (!ordered && pair->hostSession.match().resyncing()) {
            ordered = true;
            orderedTick = pair->hostSession.match().resync()->tick;
            CHECK(pair->hostSession.match().resync()->peers.bits() == 0b100);
        }
        if (const auto through = pair->guest.repairThrough()) {
            CHECK(pair->guest.phase() == NativeOnlinePlay::Phase::Resyncing);
            CHECK(pair->guest.scene() == old);
            CHECK(*through >= repaired);
            CHECK(*through <= orderedTick);
            if (*through > repaired) {
                ++slices;
                repaired = *through;
            }
            pair->draw(pair->guest, pair->guestDevice);
        }
        if (ordered && !pair->hostSession.match().resyncing() &&
            !pair->guestSession.match().resyncing()) {
            rebuiltAt = frame;
        }
    }
    REQUIRE(ordered);
    REQUIRE(rebuiltAt > 0);
    CHECK(repaired == orderedTick);
    CHECK(slices > 1);
    CHECK_FALSE(pair->guest.repairThrough());
    CHECK(orderedTick % MatchSession::kNativeAgreementPeriod == 0);
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->host.failure() == NativeOnlinePlay::Failure::None);
    CHECK(pair->guest.failure() == NativeOnlinePlay::Failure::None);
    CHECK(pair->guest.confirmedTick() >= orderedTick);

    const u64 resumed = pair->guest.simulatedTick();
    for (u32 frame = 0; frame < 150; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].move = {{frame % 40 < 20 ? 1.0f : -1.0f, 0}, 0.5f};
        second[kGuestDevice].move = {{frame % 30 < 15 ? -1.0f : 1.0f, 0}, 0.5f};
        pair->step(first, second);
    }
    CHECK(pair->guest.simulatedTick() > resumed + 100);
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->hostSession.match().nativeAgreement() != nullptr);
    CHECK(pair->hostSession.match().nativeAgreement()->agreedTick() > orderedTick);
    CHECK_FALSE(pair->hostSession.match().resyncing());
    CHECK_FALSE(pair->guestSession.match().resyncing());
}

TEST_CASE("a repair that disagrees at a prior period or the host verdict removes only the guest",
          "[native-online-play][journal][drop][assets]") {
    const bool prior = GENERATE(false, true);
    CAPTURE(prior);
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false);
    pair->settle();
    pair->synchronize();
    ++test::NativeRoom::mutableActor(pair->host, kSeats[0]).save().gold;
    if (prior) {
        ++test::NativeRoom::mutableActor(pair->guest, kSeats[0]).save().gold;
        for (u32 tick = 0; tick < 90; ++tick) {
            pair->step();
        }
        REQUIRE_FALSE(pair->hostSession.match().resyncing());
        ++test::NativeRoom::mutableActor(pair->guest, kSeats[0]).save().gold;
    }
    u64 target = 0;
    u64 repaired = 0;
    for (u32 frame = 0; frame < 600; ++frame) {
        REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
        if (const auto* request = pair->hostSession.match().resync()) {
            target = request->tick;
        }
        if (pair->guest.update({}) == NativeOnlinePlay::Phase::Failed) {
            break;
        }
        if (const auto through = pair->guest.repairThrough()) {
            repaired = *through;
        }
    }
    REQUIRE(target > 0);
    CHECK((repaired < target) == prior);
    REQUIRE(pair->guest.failure() == NativeOnlinePlay::Failure::Scene);
    CHECK_FALSE(pair->guest.repairThrough());
    for (u32 frame = 0; frame < 120; ++frame) {
        REQUIRE(pair->host.update({}) == NativeOnlinePlay::Phase::Playing);
    }
    CHECK_FALSE(pair->hostSession.match().resyncing());
    CHECK(pair->hostSession.match().dropped(2));
    CHECK(pair->host.scene()->party().size() == 1);
    CHECK(pair->host.confirmedTick() > target + 60);
}

TEST_CASE("a journal repair restores the guest's stage-opening Stop Time and agrees again",
          "[native-online-play][journal][stage-opening][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", true);
    pair->settle();
    pair->synchronize();
    REQUIRE(pair->guest.stageOpening());
    const f32 original = pair->guest.stageOpening()->stopTimeTotal;
    REQUIRE(original == 0);
    REQUIRE(pair->guest.setup());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    const_cast<NativePlaySetup*>(pair->guest.setup())->stopTimeTotal() = 7.5f;
    REQUIRE(pair->guest.stageOpening()->stopTimeTotal == original);

    auto& match = pair->hostSession.match();
    u64 ordered = 0;
    for (u32 frame = 0; frame < 600; ++frame) {
        pair->step();
        if (match.resyncing()) {
            ordered = match.resync()->tick;
        }
        if (ordered != 0 && !match.resyncing() && !pair->guestSession.match().resyncing()) {
            break;
        }
    }
    REQUIRE(ordered > 0);
    REQUIRE_FALSE(match.resyncing());
    REQUIRE_FALSE(pair->guestSession.match().resyncing());
    REQUIRE(pair->guest.setup()->stopTimeTotal() == original);
    REQUIRE(pair->guest.stageOpening());
    CHECK(pair->guest.stageOpening()->stopTimeTotal == original);
    for (u32 frame = 0; frame < 120; ++frame) {
        pair->step();
        REQUIRE_FALSE(match.resyncing());
    }
    REQUIRE(match.nativeAgreement());
    CHECK(match.nativeAgreement()->agreedTick() > ordered);
    REQUIRE(pair->guest.stageJournal());
    CHECK(pair->guest.stageJournal()->through() > ordered);
}

TEST_CASE("a guest rebuilt from the host's journal opens its HUD look again and still agrees",
          "[native-online-play][native-rollback-online][journal][hud-style][assets]") {
    auto pair =
        std::make_unique<NativePair>(immediateTower(), "", false, "L1", true, 1, false, true);
    const test::FakeHudRecord& record = pair->guestLooks.record;
    pair->settle();
    pair->synchronize();

    const auto play = [&](u32 frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].move = {{frame % 40 < 20 ? 1.0f : -1.0f, 0}, 0.5f};
        second[kGuestDevice].move = {{frame % 30 < 15 ? -1.0f : 1.0f, 0}, 0.5f};
        pair->step(first, second);
        pair->draw(pair->guest, pair->guestDevice);
    };
    for (u32 frame = 0; frame < 40; ++frame) {
        play(frame);
    }
    REQUIRE(pair->host.rollbackStatistics().nativeTicks > 0);
    REQUIRE(pair->guestLooks.opened == std::vector{std::string{kGuestLook}});
    const usize drawnBefore = record.count(kGuestLook, test::FakeHudPart::Status);
    REQUIRE(drawnBefore > 0);

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* actor = const_cast<PlayerActor*>(pair->guest.scene()->actor(kSeats[1]));
    REQUIRE(actor != nullptr);
    actor->place(actor->position() + Vec3{30, 0, 0});
    const PlayScene* diverged = pair->guest.scene();
    bool ordered = false;
    bool rebuilt = false;
    u64 orderedTick = 0;
    for (u32 frame = 0; frame < 600 && !rebuilt; ++frame) {
        play(frame);
        if (!ordered && pair->hostSession.match().resyncing()) {
            ordered = true;
            orderedTick = pair->hostSession.match().resync()->tick;
        }
        rebuilt = ordered && !pair->hostSession.match().resyncing() &&
                  !pair->guestSession.match().resyncing();
    }
    REQUIRE(rebuilt);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->guest.scene() != diverged);

    REQUIRE(pair->guest.scene()->towerShop() != nullptr);
    CHECK(pair->guest.scene()->towerShop()->items().size() ==
          pair->host.scene()->towerShop()->items().size());
    CHECK(pair->guest.scene()->takesShopOrders(kSeats[1]));

    CHECK(pair->guestLooks.opened == std::vector<std::string>(2, std::string{kGuestLook}));
    REQUIRE(pair->guestLooks.parties.size() == 2);
    CHECK(pair->guestLooks.parties.back() == pair->guestLooks.parties.front());
    CHECK(record.letGo == std::vector<u32>{1, 0});

    REQUIRE(pair->hostSession.match().nativeAgreement() != nullptr);
    const u64 agreedAtRebuild =
        std::max(pair->hostSession.match().nativeAgreement()->agreedTick(), orderedTick);
    const usize drawnRebuilt = record.count(kGuestLook, test::FakeHudPart::Status);
    const u64 resumed = pair->guest.simulatedTick();
    for (u32 frame = 0; frame < 150; ++frame) {
        play(frame);
        CHECK_FALSE(pair->hostSession.match().resyncing());
    }
    CHECK(pair->guest.simulatedTick() > resumed + 100);
    CHECK(record.count(kGuestLook, test::FakeHudPart::Status) > drawnRebuilt);
    CHECK(pair->host.failure() == NativeOnlinePlay::Failure::None);
    CHECK(pair->guest.failure() == NativeOnlinePlay::Failure::None);
    REQUIRE(pair->hostSession.match().nativeAgreement() != nullptr);
    CHECK(pair->hostSession.match().nativeAgreement()->agreedTick() > agreedAtRebuild);
    CHECK_FALSE(pair->guestSession.match().resyncing());
    CHECK(pair->guestLooks.opened.size() == 2);
}

TEST_CASE("a rebuilt guest keeps the input it sent before the host received it",
          "[native-online-play][native-rollback-online][journal][assets]") {
    NativeCommandTrace sent;
    u64 served = 0;
    std::optional<u64> sentWhenServed;
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", true);
    pair->settle();
    pair->synchronize();

    const auto guestPeer = pair->guestSession.match().localPeer();
    pair->guestWire.beforeSend = [&](std::span<const u8> bytes, auto) {
        sent.observe(bytes, guestPeer);
        return PeerTransport::SendResult::Sent;
    };
    pair->hostWire.beforeSend = [&](std::span<const u8> bytes, auto) {
        if (const auto chunk = JournalPacket::decode(bytes)) {
            for (const auto& command : chunk->commands) {
                if (command.seat == kSeats[1]) {
                    served = std::max(served, command.tick);
                }
            }
            if (chunk->last && !sentWhenServed) {
                sentWhenServed = sent.latest(kSeats[1]);
            }
        }
        return PeerTransport::SendResult::Sent;
    };
    pair->guestWire.latency = 6;
    for (u32 frame = 0; frame < 40; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].move = {{1, 0}, 0.5f};
        second[kGuestDevice].move = {{-1, 0}, 0.5f};
        pair->step(first, second);
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* actor = const_cast<PlayerActor*>(pair->guest.scene()->actor(kSeats[1]));
    REQUIRE(actor != nullptr);
    actor->place(actor->position() + Vec3{30, 0, 0});
    bool ordered = false;
    u32 rebuiltAt = 0;
    u64 orderedTick = 0;
    const auto play = [&](u32 frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].move = {{frame % 40 < 20 ? 1.0f : -1.0f, 0}, 0.5f};
        if (!ordered) {

            second[kGuestDevice].move = {{frame % 30 < 15 ? -1.0f : 1.0f, 0}, 0.5f};
        }
        pair->step(first, second);
    };
    for (u32 frame = 0; frame < 600 && rebuiltAt == 0; ++frame) {
        play(frame);
        if (!ordered && pair->hostSession.match().resyncing()) {
            ordered = true;
            orderedTick = pair->hostSession.match().resync()->tick;
        }
        if (ordered && !pair->hostSession.match().resyncing() &&
            !pair->guestSession.match().resyncing()) {
            rebuiltAt = frame;
        }
    }
    REQUIRE(ordered);
    REQUIRE(rebuiltAt > 0);
    REQUIRE(sentWhenServed);
    CHECK(*sentWhenServed > served);
    CHECK(pair->guest.failure() == NativeOnlinePlay::Failure::None);

    const u64 resumed = pair->guest.simulatedTick();
    for (u32 frame = 0; frame < 150; ++frame) {
        play(frame);
    }
    CHECK(pair->guest.simulatedTick() > resumed + 100);
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->hostSession.match().nativeAgreement() != nullptr);
    CHECK(pair->hostSession.match().nativeAgreement()->agreedTick() > orderedTick);
    CHECK_FALSE(pair->hostSession.match().resyncing());
    CHECK_FALSE(pair->guestSession.match().resyncing());
    pair->guestWire.beforeSend = {};
    pair->hostWire.beforeSend = {};
}
}
