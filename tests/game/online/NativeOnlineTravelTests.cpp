#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <span>
#include <string_view>

#include "NativeOnlinePlayFixture.h"
#include "TestSupport.h"
#include "expansions/shared/app/LegendsGateways.h"
#include "game/characters/Party.h"
#include "game/level/LevelCatalog.h"
#include "game/netplay/OnlinePair.h"
#include "game/netplay/OnlineParty.h"
#include "game/online/ExpansionStages.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativeRoom.h"
#include "game/players/PlayerActor.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/tower/LevelBeaten.h"

namespace {
TEST_CASE("expansion stage identities admit only installed canonical maps",
          "[expansion-online][netplay]") {
    const LevelCatalog catalog{};
    for (const u8 world : {u8{0}, u8{1}}) {
        const auto platform = static_cast<LegendsPlatform>(world);
        const auto required = static_cast<u8>(1U << world);
        REQUIRE(ExpansionStages::maps(platform).size() == (world == 0 ? 34 : 41));
        for (const auto name : ExpansionStages::maps(platform)) {
            CAPTURE(name);
            const auto ref = ExpansionStages::resolve(name, platform, required);
            REQUIRE(ref);
            CHECK_FALSE(ExpansionStages::resolve(name, {}, 3 ^ required));
            CHECK_FALSE(ExpansionStages::resolve(name, static_cast<LegendsPlatform>(1 - world), 3));
            const auto id = NativeOnlinePlay::sceneId(catalog, *ref);
            REQUIRE(id);
            CHECK(NativeOnlinePlay::levelOf(catalog, *id) == ref);
            auto fake = *ref;
            fake.directory = "another/path";
            CHECK_FALSE(NativeOnlinePlay::sceneId(catalog, fake));
        }
    }
    CHECK_FALSE(ExpansionStages::resolve("../tower2", {}, 3));
    CHECK_FALSE(ExpansionStages::levelOf(0xff00));
    CHECK_FALSE(ExpansionStages::levelOf(0xffff));
    CHECK_FALSE(ExpansionStages::levelOf(65536));
}

TEST_CASE("expansion maps travel as a party and return to native play",
          "[expansion-online][native-online-play][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const auto worlds = legendsGatewayWorlds(root, {}, std::filesystem::current_path(), true);
    if (ExpansionStages::mask(worlds) != 3) {
        SKIP("Both optional campaigns are required");
    }
    test::NativeRoom room({.expansions = 3});
    const auto travel = [&](std::string_view command, std::string_view stage) {
        CAPTURE(command, stage);
        const auto before = room.epoch();
        REQUIRE(room.hostMatch().requestConsole({0, std::string{command}}));
        for (u32 frame = 0; frame < 900 && room.epoch() == before; ++frame) {
            room.step();
        }
        REQUIRE(room.epoch() > before);
        room.arrive(stage);
        for (u32 tick = 0; tick < 120; ++tick) {
            room.stepMoving();
        }
        room.synchronize();
        const auto agreement = room.host().play.stageDigest();
        REQUIRE(agreement);
        CHECK(room.machines.back()->play.stageDigest() == agreement);
        CHECK(room.resyncFrames == 0);
    };
    travel("goto n64 tower2", "tower2");
    travel("goto mount1", "mount1");
    travel("goto dreamcast levelt1", "levelt1");
    travel("goto levelb1", "levelb1");
    travel("goto back", "L1");
}

TEST_CASE("Dreamcast coin room timeout restores the parked level for both online players",
          "[expansion-online][coin-room][native-online-play][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const auto worlds = legendsGatewayWorlds(root, {}, std::filesystem::current_path(), true);
    if ((ExpansionStages::mask(worlds) & 2) == 0) {
        SKIP("Dreamcast campaign is not installed");
    }
    test::NativeRoom room({.expansions = 2});
    const auto transition = [&](std::string_view name, MatchTransition kind, u32 limit) {
        const auto previous = room.epoch();
        for (u32 frame = 0; frame < limit && room.epoch() == previous; ++frame) {
            room.step();
        }
        REQUIRE(room.epoch() > previous);
        room.arrive(name);
        REQUIRE(room.hostMatch().context().transition == kind);
    };
    REQUIRE(room.hostMatch().requestConsole({0, "goto dreamcast levelb5"}));
    transition("levelb5", MatchTransition::Travel, 900);
    const auto* source = room.host().play.scene();
    constexpr Vec3 kIcon{-39.7f, -15.2f, -65.7f};
    for (auto& machine : room.machines) {
        test::NativeRoom::mutableActor(machine->play, 0).place(kIcon);
    }
    transition("levels4", MatchTransition::SecretEnter, 900);
    for (auto& machine : room.machines) {
        test::NativeRoom::mutableActor(machine->play, 0).save().classUnlock = 0x8;
    }
    transition("levelb5", MatchTransition::SecretReturn, 3600);
    CHECK(room.host().play.scene() == source);
    REQUIRE(room.host().play.stageReturn());
    for (auto& machine : room.machines) {
        CHECK(test::NativeRoom::mutableActor(machine->play, 0).save().classUnlock == 0);
        CHECK(glm::distance(test::NativeRoom::mutableActor(machine->play, 0).position(), kIcon) <
              3.0f);
    }
    const auto digest = room.host().play.stageDigest();
    REQUIRE(digest);
    CHECK(room.machines.back()->play.stageDigest() == digest);
    CHECK(room.resyncFrames == 0);
}

TEST_CASE("an online Sumner gateway moves the entire party into the N64 tower",
          "[expansion-online][gateways][assets]") {
    const auto root = test::assetOrSkip("WEAPONS/ANIM.PS2").parent_path().parent_path();
    const auto worlds = legendsGatewayWorlds(root, {}, std::filesystem::current_path(), true);
    if ((ExpansionStages::mask(worlds) & 1) == 0) {
        SKIP("N64 campaign is not installed");
    }
    test::NativeRoom room({.expansions = 1});
    for (auto& machine : room.machines) {
        auto& actor = test::NativeRoom::mutableActor(machine->play, 0);
        actor.save().progress().relics.addShard(11);
        actor.place({3.3f, 2.1f, -49.0f});
    }
    const auto& menu = room.host().play.scene()->dialogue().hintMenu();
    for (u32 tick = 0; tick < 600 && !menu.active(); ++tick) {
        room.step();
    }
    REQUIRE(menu.active());
    REQUIRE(menu.topics().definition().items.size() == 5);
    const auto press = [&](bool select) {
        std::array<SessionInputs::Frame, 2> inputs{};
        inputs[0][0].menu.down = !select;
        inputs[0][0].menu.select = select;
        room.step(inputs);
        for (u32 tick = 0; tick < 4; ++tick) {
            room.step();
        }
    };
    for (u32 row = 0; row < 4; ++row) {
        press(false);
    }
    press(true);
    REQUIRE(menu.reading());
    REQUIRE(menu.page().selection() == 1);
    const auto original = room.epoch();
    press(true);
    for (u32 tick = 0; tick < 600 && room.epoch() == original; ++tick) {
        room.step();
    }
    REQUIRE(room.epoch() > original);
    room.arrive("tower2");
    CHECK(room.resyncFrames == 0);
}

TEST_CASE("native online travel drains the terminal tick and retains the native shop party",
          "[native-online-play][native-travel][native-shop][assets]") {
    const bool autoSave = GENERATE(false, true);
    CAPTURE(autoSave);
    auto pair = std::make_unique<NativePair>(immediateTower(), "", autoSave);
    std::array<const PartyMember*, 2> savedFrom{};
    for (usize machine = 0; machine < savedFrom.size(); ++machine) {
        auto& store = machine == 0 ? pair->hostStore : pair->guestStore;
        store.hook = [&saved = savedFrom[machine],
                      checked = store.hook](std::span<PartyMember> members) {
            checked(members);
            saved = members.data();
        };
    }
    pair->settle();
    pair->synchronize();

    REQUIRE(pair->host.scene()->towerShop() != nullptr);
    REQUIRE(pair->guest.scene()->towerShop() != nullptr);
    CHECK(pair->host.scene()->towerShop()->items().size() ==
          pair->guest.scene()->towerShop()->items().size());
    CHECK(pair->host.scene()->takesShopOrders(kSeats[0]));
    const auto epoch = pair->hostSession.match().context().epoch;
    bool observedDrain = false;
    u64 sourceTick = 0;
    for (u32 frame = 0; frame < 1800 && pair->hostSession.match().context().epoch == epoch;
         ++frame) {
        pair->placeOnPortal(pair->host, "G1");
        pair->placeOnPortal(pair->guest, "G1");
        REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
        if (pair->hostSession.match().context().epoch != epoch) {
            const auto& next = pair->hostSession.match().context();
            REQUIRE(next.transition == MatchTransition::Travel);
            REQUIRE(next.sourceEpoch == epoch);
            sourceTick = next.sourceTick;
            CHECK(sourceTick == pair->host.simulatedTick());
            CHECK(sourceTick == pair->host.confirmedTick());
            const auto before = pair->guest.simulatedTick();
            const auto confirmedBefore = pair->guest.confirmedTick();

            pair->guestSession.update(0);
            if (pair->guestSession.match().context().epoch == epoch) {
                REQUIRE(pair->guestSession.match().nativeDraining());
            } else {

                CHECK(confirmedBefore == sourceTick);
                CHECK(pair->guest.outcome() == NativeRollbackDriver::Status::Travel);
                CHECK(pair->guestSession.match().context().sourceTick == sourceTick);
            }
            CHECK(pair->guest.simulatedTick() == before);
            CHECK(pair->guest.scene()->world()->ref().isTower());
            CHECK(before <= sourceTick);
            observedDrain = true;
        }
        REQUIRE(pair->guest.update({}) != NativeOnlinePlay::Phase::Failed);
    }
    REQUIRE(observedDrain);
    REQUIRE(sourceTick > 0);
    REQUIRE(pair->guest.simulatedTick() == sourceTick);
    REQUIRE(pair->guestSession.match().context().sourceTick == sourceTick);
    REQUIRE(pair->host.pause(kHostDevice));
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Loading);
    for (u32 frame = 0; frame < 3600 && (pair->host.phase() != NativeOnlinePlay::Phase::Playing ||
                                         pair->guest.phase() != NativeOnlinePlay::Phase::Playing);
         ++frame) {
        pair->step();
        if (pair->host.phase() == NativeOnlinePlay::Phase::Paused) {

            REQUIRE(pair->host.resume(kHostDevice));
        }
    }
    REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->host.scene());
    REQUIRE(pair->guest.scene());
    CHECK(pair->host.scene()->world()->ref().name == "G1");
    CHECK(pair->guest.scene()->world()->ref().name == "G1");
    CHECK(pair->host.scene()->towerShop() == nullptr);
    CHECK(pair->guest.scene()->towerShop() == nullptr);

    CHECK_FALSE(pair->host.scene()->dialogue().levelBeaten().has_value());
    CHECK_FALSE(pair->guest.scene()->dialogue().levelBeaten().has_value());
    const LevelRef fields = pair->host.scene()->world()->ref();
    CHECK(pair->hostSession.match().context() == pair->guestSession.match().context());
    for (const auto seat : kSeats) {
        CHECK(pair->host.scene()->actor(seat)->save().name ==
              pair->guest.scene()->actor(seat)->save().name);
        CHECK_FALSE(pair->host.scene()->party()[seat == 1 ? 0 : 1].slot);
        CHECK_FALSE(pair->guest.scene()->party()[seat == 1 ? 0 : 1].slot);
    }

    pair->settle();
    pair->synchronize();

    for (const auto* play : {&pair->host, &pair->guest}) {
        for (const auto& member : play->scene()->participants()) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            auto& runtime = const_cast<PlayerRuntime&>(member);
            runtime.actor.save().gold = 10000 + runtime.actor.player();
            runtime.turbo.add(37.0f);
            runtime.helpHeard = {HelpMessages::kFirstTurboName};
            runtime.levelKills = runtime.actor.player() + 2;
        }
    }
    const auto sourceEpoch = pair->hostSession.match().context().epoch;
    for (u32 frame = 0; frame < 1800 && (pair->host.phase() != NativeOnlinePlay::Phase::Shopping ||
                                         pair->guest.phase() != NativeOnlinePlay::Phase::Shopping);
         ++frame) {

        if (pair->host.scene() && pair->host.scene()->world()->ref().name == "G1") {
            pair->placeOnPortal(pair->host);
        }
        if (pair->guest.scene() && pair->guest.scene()->world()->ref().name == "G1") {
            pair->placeOnPortal(pair->guest);
        }
        pair->step();
    }
    REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Shopping);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Shopping);
    REQUIRE(pair->host.shopScene());
    REQUIRE(pair->guest.shopScene());
    CHECK(pair->hostSession.match().context() == pair->guestSession.match().context());
    CHECK(pair->hostSession.match().context().transition == MatchTransition::Shop);
    CHECK(pair->hostSession.match().context().sourceEpoch == sourceEpoch);
    CHECK(pair->hostSession.match().context().sourceTick > 0);
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK(pair->guestStore.autoSaves == 0);
    const auto hostMembers = pair->host.shopScene()->session().party();
    const auto guestMembers = pair->guest.shopScene()->session().party();
    REQUIRE(hostMembers.size() == kSeats.size());
    REQUIRE(guestMembers.size() == kSeats.size());
    for (usize i = 0; i < kSeats.size(); ++i) {
        const auto& host = hostMembers[i];
        const auto& guest = guestMembers[i];
        CAPTURE(i, host.player, guest.player);
        CHECK(host.player == kSeats[i]);
        CHECK(guest.player == kSeats[i]);
        CHECK_FALSE(host.slot);
        CHECK_FALSE(guest.slot);
        CHECK(host.fallen == guest.fallen);
        CHECK(host.turbo == 0);
        CHECK(host.turbo == guest.turbo);
        CHECK(std::ranges::find(host.helpHeard, HelpMessages::kFirstTurboName) !=
              host.helpHeard.end());
        CHECK(host.helpHeard == guest.helpHeard);
        REQUIRE(host.resultsCheckpoint);
        REQUIRE(guest.resultsCheckpoint);
        CHECK(host.resultsCheckpoint->kills >= host.player + 2);
        CHECK(host.resultsCheckpoint->gold == guest.resultsCheckpoint->gold);
        CHECK(host.resultsCheckpoint->experience == guest.resultsCheckpoint->experience);
        CHECK(host.resultsCheckpoint->kills == guest.resultsCheckpoint->kills);
        const auto first = CharacterProfile::capture(host.save);
        const auto second = CharacterProfile::capture(guest.save);
        REQUIRE(first);
        REQUIRE(second);
        CHECK(CharacterProfilePacket::encode(*first) == CharacterProfilePacket::encode(*second));
    }

    const auto shopEpoch = pair->hostSession.match().context().epoch;
    REQUIRE(pair->host.pause(kHostDevice));
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Shopping);
    const auto localLane = [](const NativeOnlinePlay& play, s32 seat) -> const ShopLane& {
        const auto& lanes = play.shopScene()->session().lanes();
        const auto found =
            std::ranges::find(lanes, seat, [](const ShopLane& lane) { return lane.member.player; });
        REQUIRE(found != lanes.end());
        return *found;
    };
    REQUIRE(localLane(pair->host, kSeats[0]).phase == ShopPhase::Tally);

    for (u32 frame = 0; frame < 20; ++frame) {
        REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
    }
    REQUIRE(pair->guest.update({}) != NativeOnlinePlay::Phase::Failed);
    CHECK(pair->guestSession.match().shop().held() == 0);
    for (const s32 seat : kSeats) {
        CAPTURE(seat);
        CHECK(localLane(pair->guest, seat).phase == localLane(pair->host, seat).phase);
        CHECK(localLane(pair->guest, seat).cursor == localLane(pair->host, seat).cursor);
    }
    for (u32 frame = 0; frame < 90; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].menu.select = second[kGuestDevice].menu.select = frame % 10 == 0;
        pair->step(first, second);
    }
    CHECK(localLane(pair->host, kSeats[0]).phase == ShopPhase::Tally);
    CHECK(localLane(pair->guest, kSeats[0]).phase == ShopPhase::Tally);
    CHECK(localLane(pair->host, kSeats[1]).phase != ShopPhase::Tally);
    REQUIRE(pair->host.resume(kHostDevice));
    for (u32 frame = 0; frame < 3600; ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        if (frame % 60 == 0) {
            first[kHostDevice].menu.start = second[kGuestDevice].menu.start = true;
        } else if (frame % 60 == 30) {
            first[kHostDevice].menu.select = second[kGuestDevice].menu.select = true;
        }
        pair->step(first, second);
        if (pair->host.phase() == NativeOnlinePlay::Phase::Playing &&
            pair->guest.phase() == NativeOnlinePlay::Phase::Playing) {
            break;
        }
    }
    REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->host.scene());
    REQUIRE(pair->guest.scene());
    CHECK(pair->host.scene()->world()->isTower());
    CHECK(pair->guest.scene()->world()->isTower());

    const std::optional<LevelBeaten> beaten = LevelBeaten{fields.realmId, fields.index};
    CHECK(pair->host.scene()->dialogue().levelBeaten() == beaten);
    CHECK(pair->guest.scene()->dialogue().levelBeaten() == beaten);
    CHECK(pair->hostSession.match().context() == pair->guestSession.match().context());
    CHECK(pair->hostSession.match().context().sourceEpoch == shopEpoch);
    CHECK(pair->hostSession.match().context().sourceTick == 0);
    CHECK(pair->hostStore.autoSaves == 1);
    CHECK(pair->guestStore.autoSaves == 1);
    CHECK(savedFrom[0] == pair->hostParty.localMembers().data());
    CHECK(savedFrom[1] == pair->guestParty.localMembers().data());
    CHECK(pair->hostParty.localMembers()[0].save.classUnlock == 0xFFFF);
    CHECK(pair->guestParty.localMembers()[0].save.classUnlock == 0xFFFF);
    for (const auto* play : {&pair->host, &pair->guest}) {
        for (const auto& member : play->scene()->participants()) {
            CHECK_FALSE(member.slot);
            CHECK_FALSE(member.resultsCheckpoint);
            CHECK(std::ranges::find(member.helpHeard, HelpMessages::kFirstTurboName) !=
                  member.helpHeard.end());
        }
    }
}

TEST_CASE("native secret travel resumes each retained parent and commits only local rewards",
          "[native-online-play][native-secret][assets]") {

    auto pair = std::make_unique<NativePair>(immediateTower(), "B1");
    pair->settle();
    pair->synchronize();
    const auto towerEpoch = pair->hostSession.match().context().epoch;
    for (u32 frame = 0; frame < 1800 && pair->hostSession.match().context().epoch == towerEpoch;
         ++frame) {
        pair->placeOnPortal(pair->host, "B2");
        pair->placeOnPortal(pair->guest, "B2");
        pair->step();
    }
    REQUIRE(pair->hostSession.match().context().transition == MatchTransition::Travel);
    for (u32 frame = 0; frame < 3600 && (pair->host.phase() != NativeOnlinePlay::Phase::Playing ||
                                         pair->guest.phase() != NativeOnlinePlay::Phase::Playing);
         ++frame) {
        pair->step();
    }
    REQUIRE(pair->host.scene());
    REQUIRE(pair->guest.scene());
    REQUIRE(pair->host.scene()->world()->ref().name == "B2");
    REQUIRE(pair->guest.scene()->world()->ref().name == "B2");
    pair->settle();
    pair->synchronize();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* hostParent = const_cast<PlayScene*>(pair->host.scene());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* guestParent = const_cast<PlayScene*>(pair->guest.scene());
    const auto* hostWorld = hostParent->world();
    const auto* guestWorld = guestParent->world();
    const auto parentEpoch = pair->hostSession.match().context().epoch;
    for (auto* scene : {hostParent, guestParent}) {
        for (const auto seat : kSeats) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            const_cast<PlayerActor*>(scene->actor(seat))->save().gold += 250 + seat;
            scene->awardExperience(seat, 100, true);
        }
    }
    const auto parentResults = hostParent->levelResults();
    for (u32 frame = 0; frame < 1800 && pair->hostSession.match().context().epoch == parentEpoch;
         ++frame) {
        pair->placeOnPortal(pair->host, "S4", true);
        pair->placeOnPortal(pair->guest, "S4", true);
        pair->step();
    }
    REQUIRE(pair->hostSession.match().context().transition == MatchTransition::SecretEnter);
    REQUIRE(pair->guestSession.match().context() == pair->hostSession.match().context());
    const auto hostFrozen = hostWorld->scene().geometry();
    const auto guestFrozen = guestWorld->scene().geometry();
    const auto consumed = [](const PlayScene& scene) {
        usize count = 0;
        for (usize index = 0; index < scene.portals().size(); ++index) {
            const auto& portal = scene.portals().portal(index);
            count += portal.secret && portal.consumed ? 1 : 0;
        }
        return count;
    };
    CHECK(consumed(*hostParent) == 1);
    CHECK(consumed(*guestParent) == 1);
    for (u32 frame = 0; frame < 3600 && (pair->host.phase() != NativeOnlinePlay::Phase::Playing ||
                                         pair->guest.phase() != NativeOnlinePlay::Phase::Playing);
         ++frame) {
        pair->step();
    }
    REQUIRE(pair->host.scene());
    REQUIRE(pair->guest.scene());
    REQUIRE(pair->host.scene()->world()->ref().name == "S4");
    REQUIRE(pair->guest.scene()->world()->ref().name == "S4");
    CHECK(pair->host.scene() != hostParent);
    CHECK(pair->guest.scene() != guestParent);
    pair->settle();
    pair->synchronize();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* hostChallenge = const_cast<PlayScene*>(pair->host.scene());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* guestChallenge = const_cast<PlayScene*>(pair->guest.scene());
    REQUIRE(hostChallenge->challenge().totalCoins() > 0);
    REQUIRE(hostChallenge->challenge().totalCoins() == guestChallenge->challenge().totalCoins());
    for (auto* scene : {hostChallenge, guestChallenge}) {
        for (const auto seat : kSeats) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            const_cast<PlayerActor*>(scene->actor(seat))->save().gold += 125;
            scene->awardExperience(seat, 80, true);
        }
    }
    const auto& items = hostChallenge->world()->placedItems();
    REQUIRE(items.size() == guestChallenge->world()->placedItems().size());
    for (usize index = 0; index < items.size(); ++index) {
        const auto& coin = items.item(index);
        if (coin.subtype != 1 || !coin.visible || coin.taken) {
            continue;
        }
        pair->synchronize();
        CHECK(coin.position == guestChallenge->world()->placedItems().item(index).position);
        for (auto* scene : {hostChallenge, guestChallenge}) {
            for (const auto seat : kSeats) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                const_cast<PlayerActor*>(scene->actor(seat))->place(coin.position);
            }
        }
        pair->step();
        pair->step();
    }
    REQUIRE(hostChallenge->challenge().coinsLeft() == 0);
    REQUIRE(guestChallenge->challenge().coinsLeft() == 0);
    REQUIRE(hostChallenge->challenge().won());
    REQUIRE(guestChallenge->challenge().won());
    const auto reward = hostChallenge->challenge().rewardMask();
    REQUIRE(reward != 0);
    CHECK(guestChallenge->challenge().rewardMask() == reward);
    CHECK(pair->hostUnlocks.masks.empty());
    CHECK(pair->guestUnlocks.masks.empty());
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK(pair->guestStore.autoSaves == 0);
    const auto challengeResults = hostChallenge->levelResults();
    const auto challengeEpoch = pair->hostSession.match().context().epoch;
    REQUIRE(hostChallenge->scroll().active());
    REQUIRE(guestChallenge->scroll().active());
    for (u32 frame = 0; frame < 1200 && pair->hostSession.match().context().epoch == challengeEpoch;
         ++frame) {

        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].menu.select = second[kGuestDevice].menu.select = frame % 30 == 0;
        pair->step(first, second);
    }
    CHECK_FALSE(hostChallenge->scroll().active());
    CHECK_FALSE(guestChallenge->scroll().active());
    REQUIRE(pair->hostSession.match().context().transition == MatchTransition::SecretReturn);
    REQUIRE(pair->hostSession.match().context().challengeWon);
    const auto checkFrozen = [](const SceneGeometry& actual, const SceneGeometry& expected) {
        CHECK(actual.layout == expected.layout);
        CHECK(actual.objectCount == expected.objectCount);
        CHECK(actual.darken == expected.darken);
        REQUIRE(actual.objects.size() == expected.objects.size());
        for (usize index = 0; index < actual.objects.size(); ++index) {
            CAPTURE(index);
            CHECK(actual.objects[index].index == expected.objects[index].index);
            CHECK(actual.objects[index].continuity == expected.objects[index].continuity);
            CHECK(actual.objects[index].local == expected.objects[index].local);
            CHECK(actual.objects[index].alpha == expected.objects[index].alpha);
            CHECK(actual.objects[index].visible == expected.objects[index].visible);
        }
    };
    checkFrozen(hostWorld->scene().geometry(), hostFrozen);
    checkFrozen(guestWorld->scene().geometry(), guestFrozen);
    for (u32 frame = 0; frame < 3600 && (pair->host.phase() != NativeOnlinePlay::Phase::Playing ||
                                         pair->guest.phase() != NativeOnlinePlay::Phase::Playing);
         ++frame) {
        pair->step();
    }
    REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->host.scene() == hostParent);
    CHECK(pair->guest.scene() == guestParent);
    CHECK(hostParent->world() == hostWorld);
    CHECK(guestParent->world() == guestWorld);
    CHECK_FALSE(hostParent->secretTravel());
    CHECK_FALSE(guestParent->secretTravel());
    CHECK(consumed(*hostParent) == 1);
    CHECK(consumed(*guestParent) == 1);
    CHECK(pair->hostUnlocks.masks == std::vector<u16>{reward});
    CHECK(pair->guestUnlocks.masks == std::vector<u16>{reward});
    CHECK(pair->hostStore.autoSaves == 1);
    CHECK(pair->guestStore.autoSaves == 1);
    CHECK(pair->hostParty.localMembers()[0].save.classUnlock == reward);
    CHECK(pair->guestParty.localMembers()[0].save.classUnlock == reward);
    REQUIRE(hostParent->levelResults().size() == kSeats.size());
    REQUIRE(guestParent->levelResults().size() == kSeats.size());
    for (usize index = 0; index < kSeats.size(); ++index) {
        const auto actual = hostParent->levelResults()[index];
        CHECK(actual.totals == guestParent->levelResults()[index].totals);
        CHECK(actual.totals == challengeResults[index].totals);
        CHECK(actual.totals[0] >= parentResults[index].totals[0] + 125);
        CHECK(actual.totals[2] > parentResults[index].totals[2]);
        CHECK_FALSE(hostParent->party()[index].slot);
        CHECK_FALSE(guestParent->party()[index].slot);
    }
    for (u32 frame = 0; frame < 120; ++frame) {
        pair->step();
    }
    CHECK(pair->hostUnlocks.masks.size() == 1);
    CHECK(pair->guestUnlocks.masks.size() == 1);
    CHECK(pair->hostStore.autoSaves == 1);
    CHECK(pair->guestStore.autoSaves == 1);
}
TEST_CASE(
    "a parent resumed from a secret challenge rebuilds a guest divergence from its stage chain",
    "[native-online-play][native-secret][journal][assets]") {
    PlayOptions options;
    options.welcome = false;
    auto pair = std::make_unique<NativePair>(options, "B1", false, "B2");
    pair->settle();
    pair->synchronize();
    const auto arrive = [&](std::string_view name) {
        for (u32 frame = 0;
             frame < 3600 && (pair->host.phase() != NativeOnlinePlay::Phase::Playing ||
                              pair->guest.phase() != NativeOnlinePlay::Phase::Playing);
             ++frame) {
            pair->step();
        }
        REQUIRE(pair->host.scene());
        REQUIRE(pair->guest.scene());
        REQUIRE(pair->host.scene()->world()->ref().name == name);
        REQUIRE(pair->guest.scene()->world()->ref().name == name);
        pair->settle();
        pair->synchronize();
    };
    const auto& portals = pair->host.scene()->portals();
    usize portalIndex = 0;
    while (portalIndex < portals.size() &&
           (!portals.portal(portalIndex).secret || !portals.portal(portalIndex).destination ||
            portals.portal(portalIndex).destination->name != "S4")) {
        ++portalIndex;
    }
    REQUIRE(portalIndex < portals.size());
    const auto at = portals.portal(portalIndex).position;
    REQUIRE(pair->hostSession.match().requestConsole(
        {kSeats[0], std::format("goto {} {} {}", at.x, at.y, at.z)}));
    const auto parentEpoch = pair->hostSession.match().context().epoch;
    for (u32 frame = 0; frame < 1800 && pair->hostSession.match().context().epoch == parentEpoch;
         ++frame) {
        pair->step();
    }
    REQUIRE(pair->hostSession.match().context().transition == MatchTransition::SecretEnter);
    arrive("S4");
    const auto& items = pair->host.scene()->world()->placedItems();
    for (usize index = 0; index < items.size(); ++index) {
        const auto& coin = items.item(index);
        if (coin.subtype != 1 || !coin.visible || coin.taken) {
            continue;
        }
        pair->synchronize();
        for (auto* play : {&pair->host, &pair->guest}) {
            for (const auto seat : kSeats) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                const_cast<PlayerActor*>(play->scene()->actor(seat))->place(coin.position);
            }
        }
        pair->step();
        pair->step();
    }
    REQUIRE(pair->host.scene()->challenge().won());
    REQUIRE(pair->guest.scene()->challenge().won());
    const auto challengeEpoch = pair->hostSession.match().context().epoch;
    for (u32 frame = 0; frame < 1200 && pair->hostSession.match().context().epoch == challengeEpoch;
         ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].menu.select = second[kGuestDevice].menu.select = frame % 30 == 0;
        pair->step(first, second);
    }
    REQUIRE(pair->hostSession.match().context().transition == MatchTransition::SecretReturn);
    arrive("B2");
    const auto* resumed = pair->guest.scene();
    for (u32 frame = 0; frame < 40; ++frame) {
        pair->step();
    }
    pair->synchronize();

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    ++const_cast<PlayerActor*>(pair->guest.scene()->actor(kSeats[1]))->save().gold;
    bool ordered = false;
    bool recovered = false;
    u64 orderedTick = 0;
    for (u32 frame = 0; frame < 600 && !recovered; ++frame) {
        pair->step();
        if (!ordered && pair->hostSession.match().resyncing()) {
            ordered = true;
            orderedTick = pair->hostSession.match().resync()->tick;
        }
        recovered = ordered && !pair->hostSession.match().resyncing() &&
                    !pair->guestSession.match().resyncing();
    }
    REQUIRE(ordered);
    REQUIRE(recovered);

    CHECK(pair->guest.scene() != resumed);
    for (u32 frame = 0; frame < 150; ++frame) {
        pair->step();
    }
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    for (const auto seat : kSeats) {
        CHECK(pair->guest.scene()->actor(seat)->save().gold ==
              pair->host.scene()->actor(seat)->save().gold);
    }
    REQUIRE(pair->hostSession.match().nativeAgreement() != nullptr);
    CHECK(pair->hostSession.match().nativeAgreement()->agreedTick() > orderedTick);
    CHECK_FALSE(pair->hostSession.match().resyncing());
    CHECK_FALSE(pair->guestSession.match().resyncing());
}

TEST_CASE("native completion checkpoints save only local progress whatever Auto-Save says",
          "[native-online-play][native-save][native-completion][assets]") {
    (void)test::assetOrSkip("VQMOVIES/victory.avi");
    const bool autoSave = GENERATE(false, true);
    CAPTURE(autoSave);
    PlayOptions options;
    options.welcome = false;
    auto pair = std::make_unique<NativePair>(options, "", autoSave, "H4");
    pair->settle();
    pair->synchronize();
    for (const auto* play : {&pair->host, &pair->guest}) {
        REQUIRE(play->scene()->world()->level());
        REQUIRE(play->scene()->world()->level()->bossType == 44);

        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto& victory = const_cast<BossVictory&>(play->scene()->victory());
        victory.begin(44, 'H', 0, 0, false);
        for (u32 step = 0; step < 20 && victory.stage() != BossVictory::Stage::Gone; ++step) {
            victory.update(600, {});
        }
        REQUIRE(victory.stage() == BossVictory::Stage::Gone);
    }
    for (u32 frame = 0; frame < 18000 && (pair->host.phase() != NativeOnlinePlay::Phase::Shopping ||
                                          pair->guest.phase() != NativeOnlinePlay::Phase::Shopping);
         ++frame) {
        pair->step();
    }
    REQUIRE(pair->host.shopScene());
    REQUIRE(pair->guest.shopScene());
    CHECK(pair->host.shopScene()->session().visit() == ShopVisit::Completion);
    CHECK(pair->guest.shopScene()->session().visit() == ShopVisit::Completion);
    REQUIRE(pair->hostSession.match().shop().setup());
    CHECK(pair->hostSession.match().shop().setup()->ending);
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK(pair->guestStore.autoSaves == 0);
    for (u32 frame = 0; frame < 3600 && (pair->host.phase() != NativeOnlinePlay::Phase::Playing ||
                                         pair->guest.phase() != NativeOnlinePlay::Phase::Playing);
         ++frame) {
        SessionInputs::Frame first;
        SessionInputs::Frame second;
        first[kHostDevice].menu.select = second[kGuestDevice].menu.select = frame % 30 == 0;
        pair->step(first, second);
    }
    REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->host.scene()->world()->isTower());
    CHECK(pair->guest.scene()->world()->isTower());
    CHECK(pair->hostStore.autoSaves == 1);
    CHECK(pair->guestStore.autoSaves == 1);
    for (const auto& member : pair->host.scene()->party()) {
        CHECK_FALSE(member.slot);
    }
}

TEST_CASE("native GameOver finishes locally while terminal input relay remains live",
          "[native-online-play][native-finished][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    pair->settle();
    pair->synchronize();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    const_cast<PlayScene*>(pair->host.scene())->startGameOver();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    const_cast<PlayScene*>(pair->guest.scene())->startGameOver();
    for (u32 frame = 0; frame < static_cast<u32>(GameOver::kDurationTicks) + 30 &&
                        (pair->host.phase() != NativeOnlinePlay::Phase::Finished ||
                         pair->guest.phase() != NativeOnlinePlay::Phase::Finished);
         ++frame) {
        pair->step();
    }
    REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Finished);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Finished);
    CHECK(pair->host.outcome() == NativeRollbackDriver::Status::GameOver);
    CHECK(pair->guest.outcome() == NativeRollbackDriver::Status::GameOver);
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK_FALSE(pair->host.pause(kHostDevice));
    const auto hostTick = pair->host.simulatedTick();
    const auto guestTick = pair->guest.simulatedTick();
    for (u32 frame = 0; frame < 10; ++frame) {
        pair->step();
    }
    CHECK(pair->host.simulatedTick() == hostTick);
    CHECK(pair->guest.simulatedTick() == guestTick);
    CHECK(pair->hostSession.phase() == OnlineSession::Phase::Active);
    CHECK(pair->guestSession.phase() == OnlineSession::Phase::Active);
}

TEST_CASE("native terminal departure waits for exact off-cadence state agreement",
          "[native-online-play][native-terminal-barrier][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    pair->settle();
    pair->synchronize();

    while (pair->host.simulatedTick() % MatchSession::kNativeAgreementPeriod > 20) {
        pair->step();
    }
    pair->synchronize();
    const auto epoch = pair->hostSession.match().context().epoch;
    const auto* hostScene = pair->host.scene();
    const auto* guestScene = pair->guest.scene();
    for (const auto* play : {&pair->host, &pair->guest}) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto& scene = *const_cast<PlayScene*>(play->scene());
        scene.startGameOver();
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<GameOver&>(scene.gameOver()).step(GameOver::kDurationTicks - 2);
    }
    usize blockedReports = 0;
    pair->guestWire.beforeSend = [&](std::span<const u8> bytes, PacketTransport::Delivery) {
        if (NativeAgreement::recognizesTerminal(bytes)) {
            ++blockedReports;
            return PacketTransport::SendResult::Congested;
        }
        return PacketTransport::SendResult::Sent;
    };
    for (u32 frame = 0; frame < 40; ++frame) {
        pair->step();
    }
    REQUIRE(blockedReports > 0);
    const auto tick = pair->host.confirmedTick();
    REQUIRE(tick > 0);
    REQUIRE(tick % MatchSession::kNativeAgreementPeriod != 0);
    CHECK(pair->guest.confirmedTick() == tick);
    CHECK(pair->host.simulatedTick() == tick);
    CHECK(pair->guest.simulatedTick() == tick);
    CHECK_FALSE(pair->hostSession.match().nativeTerminalAgreed(epoch, tick));
    CHECK_FALSE(pair->guestSession.match().nativeTerminalAgreed(epoch, tick));
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->guest.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->host.scene() == hostScene);
    CHECK(pair->guest.scene() == guestScene);
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK(pair->guestStore.autoSaves == 0);
    CHECK(pair->hostUnlocks.masks.empty());
    CHECK(pair->guestUnlocks.masks.empty());

    pair->guestWire.beforeSend = {};
    for (u32 frame = 0; frame < 30 && (pair->host.phase() != NativeOnlinePlay::Phase::Finished ||
                                       pair->guest.phase() != NativeOnlinePlay::Phase::Finished);
         ++frame) {
        pair->step();
    }
    REQUIRE(pair->host.phase() == NativeOnlinePlay::Phase::Finished);
    REQUIRE(pair->guest.phase() == NativeOnlinePlay::Phase::Finished);
    CHECK(pair->hostSession.match().nativeTerminalAgreed(epoch, tick));
    CHECK(pair->guestSession.match().nativeTerminalAgreed(epoch, tick));
    CHECK(pair->host.simulatedTick() == tick);
    CHECK(pair->guest.simulatedTick() == tick);
}

TEST_CASE("native online failures retain the session cause without saving speculative state",
          "[native-online-play][native-failure-detail][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    pair->settle();
    pair->synchronize();
    REQUIRE(pair->host.failureDetail().empty());
    const auto completed = pair->host.simulatedTick();
    pair->hostService.closed = true;
    REQUIRE(pair->host.update({}) == NativeOnlinePlay::Phase::Failed);
    REQUIRE_FALSE(pair->hostSession.failureDetail().empty());
    CHECK(pair->host.failureDetail() == pair->hostSession.failureDetail());
    CHECK(pair->host.failureDetail() == "Room closed");
    const auto detail = std::string(pair->host.failureDetail());
    for (u32 tick = 0; tick < 20; ++tick) {
        CHECK(pair->host.update({}) == NativeOnlinePlay::Phase::Failed);
        CHECK(pair->host.failureDetail() == detail);
    }
    CHECK(pair->host.simulatedTick() == completed);
    CHECK(pair->hostStore.autoSaves == 0);
    CHECK(pair->hostUnlocks.masks.empty());
    pair->host.close();
    CHECK(pair->host.failureDetail().empty());
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Closed);
}
}
