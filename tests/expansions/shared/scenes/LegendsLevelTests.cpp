#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/SoundSet.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/io/File.h"
#include "engine/io/NativeStateDigest.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "expansions/dreamcast/characters/LegendsDreamcastVitality.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/dreamcast/level/LegendsDreamcastPortals.h"
#include "expansions/n64/formats/LegendsN64Portal.h"
#include "expansions/shared/app/LegendsHudStyles.h"
#include "expansions/shared/app/LegendsShopStyles.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"
#include "fixtures/NativeSoundBank.h"
#include "game/audio/LevelSoundscape.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/ClassData.h"
#include "game/characters/Vitality.h"
#include "game/config/GameConfig.h"
#include "game/level/ImportedLevel.h"
#include "game/players/PlayerActor.h"
#include "game/shop/ShopSession.h"
#include "game/shop/ShopSounds.h"

namespace {

using namespace gdl;
using namespace gdl::game;

TEST_CASE("a Dreamcast level holds health to the Dreamcast game's own limit",
          "[legends][dreamcast][health-limit][assets]") {
    // Its status update, 8C0C16E0, stores its 9999.0 (8C0C186C) over any health above it.
    CHECK(kLegendsDreamcastHealthLimit == 9999);
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native/levels/levelb1";
    if (!std::filesystem::is_regular_file(directory / "worlds.rom")) {
        SKIP("Dreamcast extraction is not installed");
    }
    test::FakeRenderDevice device;
    const auto objects = readFile(directory / "objects.rom");
    auto map = formats::LegendsMap::parseDreamcast(readFile(directory / "worlds.rom"), objects);
    map.textures =
        formats::decodeLegendsDreamcastTextures(objects, readFile(directory / "textures.rom"));
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::Dreamcast, directory, map);
    const LegendsLevel level(device, map, std::move(adapter), directory, test::dataDirectory());
    CHECK(level.horizontalFov(kPi / 3) == 80.0f * kPi / 180.0f);
    CHECK(level.horizontalFov(kPi / 2) == kPi / 2);
    for (const s32 characterLevel : {1, 10, 99}) {
        CAPTURE(characterLevel);
        CHECK(level.healthLimit(characterLevel) == kLegendsDreamcastHealthLimit);
    }
}

TEST_CASE("an N64 level holds health to each character's own most, as the N64 game does",
          "[legends][n64][health-limit][assets]") {
    // e0054fdc stores inventory entry 0xD, the character's own most, over more on every gain.
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/boss1";
    if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
        SKIP("Native N64 extraction is not installed");
    }
    const auto characters = test::assetOrSkip("PLAYERS").parent_path();
    auto map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"),
                                             readFile(directory / "objects.wad"),
                                             readFile(directory / "ipr.rom"));
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map);
    const LegendsLevel level(device, map, std::move(adapter), directory, characters);
    CHECK(level.healthLimit(1) == 500);
    CHECK(level.healthLimit(10) == 1400);
    CHECK(level.healthLimit(10) == mostHealth(10));
    CHECK(level.healthLimit(99) == kHealthLimit);
}

TEST_CASE("a Dreamcast level names the Dreamcast HUD look as its own",
          "[legends][dreamcast][hud-style][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native/levels/levelb1";
    if (!std::filesystem::is_regular_file(directory / "worlds.rom")) {
        SKIP("Dreamcast extraction is not installed");
    }
    test::FakeRenderDevice device;
    const auto objects = readFile(directory / "objects.rom");
    auto map = formats::LegendsMap::parseDreamcast(readFile(directory / "worlds.rom"), objects);
    map.textures =
        formats::decodeLegendsDreamcastTextures(objects, readFile(directory / "textures.rom"));
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::Dreamcast, directory, map);
    const LegendsLevel level(device, map, std::move(adapter), directory, test::dataDirectory());
    REQUIRE(level.platform() == LegendsPlatform::Dreamcast);
    // Asked as the scene asks any imported level.
    const ImportedLevel& imported = level;
    CHECK(imported.hudStyleId() == kLegendsDreamcastHudStyle);
    CHECK(imported.hudStyleId() == legendsHudStyleOf(level.platform()));
    CHECK(imported.hudStyleId() != kDarkLegacyHudStyle);
}

TEST_CASE("a Dreamcast level's narrator lines are its announcer's, or Dark Legacy's with the name",
          "[legends][dreamcast][dreamcast-announcements][assets]") {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    const auto directory = root / "levels/levelb1";
    const auto english = root.parent_path() / "disc/AUDIO";
    if (!std::filesystem::is_regular_file(directory / "worlds.rom") ||
        !std::filesystem::is_regular_file(english / "AUD_DATA.ROM") ||
        !std::filesystem::is_regular_file(english / "ANNOUNCE.BNK")) {
        SKIP("Dreamcast extraction is not installed");
    }
    test::FakeRenderDevice device;
    const auto objects = readFile(directory / "objects.rom");
    auto map = formats::LegendsMap::parseDreamcast(readFile(directory / "worlds.rom"), objects);
    map.textures =
        formats::decodeLegendsDreamcastTextures(objects, readFile(directory / "textures.rom"));
    const auto open = [&](const std::filesystem::path& at) {
        auto adapter =
            LegendsSceneAdapter::load(device, LegendsPlatform::Dreamcast, directory, map);
        return std::make_unique<LegendsLevel>(device, map, std::move(adapter), at,
                                              test::dataDirectory());
    };
    const auto played = open(directory);
    // Asked as the scene asks any imported level.
    const ImportedLevel& level = *played;
    LegendsDreamcastSounds disc;
    REQUIRE(disc.open(root));
    const auto discWord = [&](u32 token) {
        const auto sequence = disc.sequence(token);
        REQUIRE(sequence);
        REQUIRE(sequence->steps.size() == 1);
        return sequence->steps.front().clip->samples;
    };
    const AnnouncementSubject red{kWarriorClass, 2};
    using Lines = std::vector<std::string_view>;

    // Help 17's voice, S_COLLECTGOLD (0x0001005c), from the disc at 224 of 255.
    const auto gold = level.gameplayAnnouncement(Lines{"S_COLLECTGOLD"}, red);
    REQUIRE(gold);
    CHECK(gold->bank == "dreamcast/announce");
    CHECK(gold->call == 0x5c);
    CHECK(gold->volume * 255 == Catch::Approx(224));
    REQUIRE(gold->steps.size() == 1);
    CHECK(gold->steps.front().clip->samples == discWord(0x1005c));
    // A power-up taken in a party, named as FUN_8c0ddc40 names it: S_RED2, S_WAR2, S_HAS,
    // S_XSPEED.
    const auto speed = level.gameplayAnnouncement(Lines{"S_HAS", "S_XSPEED"}, red);
    REQUIRE(speed);
    const std::array<u32, 4> words{0x10010, 0x1001a, 0x10029, 0x1002c};
    REQUIRE(speed->steps.size() == words.size());
    for (usize i = 0; i < words.size(); ++i) {
        CAPTURE(i);
        CHECK(speed->steps[i].clip->samples == discWord(words[i]));
    }
    // An unknown line, one the Dreamcast does not voice and one it says only after a name.
    for (const std::string_view line : {"S_NOSUCHLINE", "S_TRANSPORTER", "S_NOWIT"}) {
        CAPTURE(line);
        CHECK_FALSE(level.gameplayAnnouncement(Lines{line}, red));
    }

    // Through a soundscape the refused "<name> is now it" is Dark Legacy's, the name first, and
    // the help line the disc's.
    const auto voices = test::scratchDirectory("dreamcast-level-announcer-voices");
    const auto bank = [&](std::string_view folder, std::string_view sound) {
        const std::array<test::NativeSoundSample, 1> samples{{{8000, std::vector<s16>(800, 4096)}}};
        test::writeNativeSoundBank(
            voices / "audio" / folder,
            std::format(
                R"({{"sounds":[{{"index":0,"name":"{}","volume":127,"sequence":[{{"sample":0,"loopStart":false,"loopBack":false}}]}}]}})",
                sound),
            samples);
    };
    bank("VOICE1", "S_NOWIT");
    bank("CLASS", "NAME");
    SoundSet character;
    REQUIRE(character.load(voices / "audio/CLASS"));
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    LevelSoundscape sounds;
    sounds.open(voices, &output, nullptr);
    sounds.bindAnnouncements(
        [&](auto lines, auto subject) { return level.gameplayAnnouncement(lines, subject); });
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture observe{&output, [&](const auto& event) {
                                           if (event.kind == SoundPlayer::Event::Kind::Play) {
                                               events.push_back(event);
                                           }
                                       }};
    REQUIRE(sounds.announce(character, "NAME", false, Lines{"S_NOWIT"}, 1000, red));
    REQUIRE(events.size() == 2);
    CHECK(events[1].after == events[0].handle);
    CHECK(std::ranges::none_of(
        events, [](const auto& event) { return event.bank == "dreamcast/announce"; }));
    events.clear();
    sounds.queueNarration("S_COLLECTGOLD", LevelSoundscape::Narrator::Either, red);
    REQUIRE(events.size() == 1);
    CHECK(events[0].bank == "dreamcast/announce");
    CHECK(events[0].call == 0x5c);
    output.stopAll();
    sounds.close();

    // A stage whose disc has the sound directory but not the ENGLISH bank says nothing of its
    // own, and Dark Legacy's narrator is heard.
    const auto bare = test::scratchDirectory("dreamcast-level-without-english");
    const auto stage = bare / "native/levels/levelb1";
    std::filesystem::create_directories(stage);
    std::filesystem::create_directories(bare / "disc/AUDIO");
    std::filesystem::copy_file(directory / "worlds.rom", stage / "worlds.rom");
    std::filesystem::copy_file(english / "AUD_DATA.ROM", bare / "disc/AUDIO/AUD_DATA.ROM");
    const auto without = open(stage);
    CHECK_FALSE(without->gameplayAnnouncement(Lines{"S_COLLECTGOLD"}, red));
    CHECK_FALSE(without->gameplayAnnouncement(Lines{"S_HAS", "S_XSPEED"}, red));
}

TEST_CASE("an N64 level names the N64 HUD look as its own", "[legends][n64][hud-style][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/boss1";
    if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
        SKIP("Native N64 extraction is not installed");
    }
    const auto characters = test::assetOrSkip("PLAYERS").parent_path();
    auto map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"),
                                             readFile(directory / "objects.wad"),
                                             readFile(directory / "ipr.rom"));
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map);
    const LegendsLevel level(device, map, std::move(adapter), directory, characters);
    REQUIRE(level.platform() == LegendsPlatform::N64);
    const ImportedLevel& imported = level;
    CHECK(imported.hudStyleId() == kLegendsN64HudStyle);
    CHECK(imported.hudStyleId() == legendsHudStyleOf(level.platform()));
    CHECK(imported.hudStyleId() != kDarkLegacyHudStyle);
}

TEST_CASE("the N64 Tower's shop keeps the Tower's song playing under the N64 look",
          "[legends][n64][shop-look-sounds][assets]") {
    // Gauntlet opens a Legends level's shop naming the level's own look as the world's game.
    const auto scratch = test::scratchDirectory("legends-level-tower-shop");
    test::FakeRenderDevice device;
    formats::LegendsMap map;
    formats::LegendsMapObject object;
    object.mesh.vertices = {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 0, 1}}};
    object.mesh.parts.push_back({0, 0, {0, 1, 2}});
    map.objects.push_back(std::move(object));
    const LegendsLevel level(device, map, std::make_unique<LegendsSceneAdapter>(),
                             scratch / "levels/tower2", scratch);
    const ImportedLevel& imported = level;
    REQUIRE(imported.hudStyleId() == kLegendsN64HudStyle);
    const LegendsHudRoots roots{.assetRoot = test::dataDirectory().parent_path(),
                                .executableDirectory = {},
                                .workingDirectory = {}};
    if (!legendsHudRoot(LegendsPlatform::N64, roots)) {
        SKIP("Native N64 extraction is not installed");
    }
    ShopSoundsSetup shop{};
    shop.visit = ShopVisit::Shop;
    shop.worldGame = imported.hudStyleId();
    const auto tower = openLegendsShopSounds(kLegendsN64HudStyle, shop, roots);
    REQUIRE(tower != nullptr);
    CHECK(tower->keepsWorldMusic());
    // From Dark Legacy's own world the N64 look plays a song of its own.
    shop.worldGame = {};
    const auto elsewhere = openLegendsShopSounds(kLegendsN64HudStyle, shop, roots);
    REQUIRE(elsewhere != nullptr);
    CHECK_FALSE(elsewhere->keepsWorldMusic());
}

TEST_CASE("a Dreamcast level answers its exits' waits for the HUD",
          "[legends][dreamcast][hud-style][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native/levels/levelt1";
    if (!std::filesystem::is_regular_file(directory / "worlds.rom")) {
        SKIP("Dreamcast extraction is not installed");
    }
    test::FakeRenderDevice device;
    const auto objects = readFile(directory / "objects.rom");
    auto map = formats::LegendsMap::parseDreamcast(readFile(directory / "worlds.rom"), objects);
    map.textures =
        formats::decodeLegendsDreamcastTextures(objects, readFile(directory / "textures.rom"));
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::Dreamcast, directory, map, 2);
    LegendsLevel level(device, map, std::move(adapter), directory, test::dataDirectory());
    const ImportedLevel& imported = level;
    for (s32 seat = 0; seat < 4; ++seat) {
        CAPTURE(seat);
        CHECK_FALSE(imported.exitUnder(seat));
    }
    // The tower's exits to the mountain's first level, which a new party may take, and to its
    // second, which it may not yet.
    const auto portals = level.adapter().dreamcastPortals();
    const auto index = [&](std::string_view name) {
        const auto found = std::ranges::find(portals, name, &LegendsDreamcastPortal::map);
        REQUIRE(found != portals.end());
        return static_cast<usize>(found - portals.begin());
    };
    const Vec3 first = portals[index("levelb1")].position;
    const Vec3 second = portals[index("levelb2")].position;
    // A spot no exit reaches.
    const Vec3 away = first + Vec3{0, 50, 0};
    for (const LegendsDreamcastPortal& portal : portals) {
        REQUIRE_FALSE(touchesDreamcastPortal(portal, away, LegendsPortalVisitor{}.radius, 2));
    }

    // Seat 1 on the first exit, seat 0 away from every exit: seat 1 waits there for seat 0,
    // and no exit is named, as the Dreamcast's HUD names none.
    const CharacterSave save;
    PlayerActor beside;
    PlayerActor on;
    beside.spawn(0, save, nullptr, away, 0);
    on.spawn(1, save, nullptr, first, 0);
    std::array<PlayerActor*, 2> party{&beside, &on};
    level.updateParty(party, 1.0f / 60, false);
    REQUIRE(level.adapter().dreamcastPortalUnlocked(index("levelb1")));
    auto under = imported.exitUnder(1);
    REQUIRE(under);
    CHECK(under->waiting);
    CHECK_FALSE(under->code);
    for (const s32 seat : {0, 2, 3}) {
        CAPTURE(seat);
        CHECK_FALSE(imported.exitUnder(seat));
    }

    // Both on it: nobody waits.
    beside.place(first);
    level.updateParty(party, 1.0f / 60, false);
    for (const s32 seat : {0, 1}) {
        CAPTURE(seat);
        under = imported.exitUnder(seat);
        REQUIRE(under);
        CHECK_FALSE(under->waiting);
        CHECK_FALSE(under->code);
    }

    // Both on the exit the tower keeps shut: nobody stands on an exit.
    REQUIRE_FALSE(level.adapter().dreamcastPortalUnlocked(index("levelb2")));
    beside.place(second);
    on.place(second);
    level.updateParty(party, 1.0f / 60, false);
    for (const s32 seat : {0, 1}) {
        CAPTURE(seat);
        CHECK_FALSE(imported.exitUnder(seat));
    }
}

TEST_CASE("an N64 level with no exit under its party names none to the HUD",
          "[legends][n64][hud-style]") {
    const auto missing = test::scratchDirectory("legends-level-no-exits");
    test::FakeRenderDevice device;
    formats::LegendsMap map;
    formats::LegendsMapObject object;
    object.mesh.vertices = {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 0, 1}}};
    object.mesh.parts.push_back({0, 0, {0, 1, 2}});
    map.objects.push_back(std::move(object));
    LegendsLevel level(device, map, std::make_unique<LegendsSceneAdapter>(),
                       missing / "levels/ice1", missing);
    REQUIRE(level.platform() == LegendsPlatform::N64);
    const ImportedLevel& imported = level;
    CHECK(imported.hudStyleId() == kLegendsN64HudStyle);
    // Neither before the party is first seen nor after: the level has no exit to stand on.
    for (s32 seat = 0; seat < 4; ++seat) {
        CAPTURE(seat);
        CHECK_FALSE(imported.exitUnder(seat));
    }
    const CharacterSave save;
    PlayerActor actor;
    actor.spawn(0, save, nullptr, Vec3{0}, 0);
    std::array<PlayerActor*, 1> party{&actor};
    level.updateParty(party, 1.0f / 60, false);
    for (s32 seat = 0; seat < 4; ++seat) {
        CAPTURE(seat);
        CHECK_FALSE(imported.exitUnder(seat));
    }
}

TEST_CASE("an N64 level answers its exits for the HUD", "[legends][n64][hud-style][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/n64/extracted/levels/tower2";
    if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
        SKIP("Native N64 extraction is not installed");
    }
    const auto characters = test::assetOrSkip("PLAYERS").parent_path();
    auto map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"),
                                             readFile(directory / "objects.wad"),
                                             readFile(directory / "ipr.rom"));
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::N64, directory, map, 2);
    REQUIRE(adapter->portals().size() == 24);
    // The tower's exits to the mountain's first two levels, which game.bin's codes name.
    const formats::LegendsN64Portal first = adapter->portals()[5];
    const formats::LegendsN64Portal second = adapter->portals()[6];
    REQUIRE(first.map == "mount1");
    REQUIRE(second.map == "mount2");
    CHECK(first.destination == 0x0201U);
    CHECK(second.destination == 0x0202U);
    LegendsLevel level(device, map, std::move(adapter), directory, characters);
    const ImportedLevel& imported = level;
    CHECK(imported.hudStyleId() == kLegendsN64HudStyle);
    for (s32 seat = 0; seat < 4; ++seat) {
        CAPTURE(seat);
        CHECK_FALSE(imported.exitUnder(seat));
    }

    // Seat 1 on the first exit, seat 0 a little way off: seat 1 waits there for seat 0. Seat 1
    // comes first in the party, so that a party place taken for a seat names the wrong one.
    const CharacterSave save;
    PlayerActor beside;
    PlayerActor on;
    beside.spawn(0, save, nullptr, first.position + Vec3{12, 0, 0}, 0);
    on.spawn(1, save, nullptr, first.position, 0);
    std::array<PlayerActor*, 2> party{&on, &beside};
    level.updateParty(party, 1.0f / 60, false);
    REQUIRE(level.adapter().portalUnlocked(5));
    auto under = imported.exitUnder(1);
    REQUIRE(under);
    CHECK(under->code == first.destination);
    CHECK(under->waiting);
    for (const s32 seat : {0, 2, 3}) {
        CAPTURE(seat);
        CHECK_FALSE(imported.exitUnder(seat));
    }

    // Both on the second, which a new party cannot take yet: named all the same, as the N64
    // names a locked pad, and nobody waits.
    REQUIRE_FALSE(level.adapter().portalUnlocked(6));
    beside.place(second.position);
    on.place(second.position);
    level.updateParty(party, 1.0f / 60, false);
    for (const s32 seat : {0, 1}) {
        CAPTURE(seat);
        under = imported.exitUnder(seat);
        REQUIRE(under);
        CHECK(under->code == second.destination);
        CHECK_FALSE(under->waiting);
    }
}

TEST_CASE("Legends rewind snapshots own the advice value and belong to one load",
          "[legends][rollback]") {
    const auto missing = test::scratchDirectory("legends-advice-rewind");
    test::FakeRenderDevice device;
    formats::LegendsMap map;
    formats::LegendsMapObject object;
    object.mesh.vertices = {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 0, 1}}};
    object.mesh.parts.push_back({0, 0, {0, 1, 2}});
    map.objects.push_back(std::move(object));
    const auto open = [&](const std::shared_ptr<LegendsAdviceState>& advice) {
        return std::make_unique<LegendsLevel>(device, map, std::make_unique<LegendsSceneAdapter>(),
                                              missing / "levels/ice1", missing, advice);
    };
    auto advice = std::make_shared<LegendsAdviceState>();
    auto first = open(advice);
    std::shared_ptr<ImportedLevel::Memento> slot;
    first->saveLocal(slot);
    REQUIRE(slot);
    REQUIRE(first->canRestoreLocal(*slot));
    const auto before = slot;
    REQUIRE(advice->admitDeath(1, 5));
    first->saveLocal(slot);
    REQUIRE(slot);
    REQUIRE(slot != before);
    REQUIRE(first->restoreLocal(*before));
    CHECK_FALSE(advice->deathShown);
    REQUIRE(first->restoreLocal(*slot));
    CHECK(advice->deathShown);
    auto otherAdvice = std::make_shared<LegendsAdviceState>();
    auto other = open(otherAdvice);
    CHECK_FALSE(other->canRestoreLocal(*slot));
    CHECK_FALSE(other->restoreLocal(*slot));
    CHECK_FALSE(otherAdvice->deathShown);
    first->setOnlineSimulation(true);
    REQUIRE_FALSE(first->restoreLocal(*before));
    first->saveLocal(slot);
    REQUIRE(first->restoreLocal(*slot));
    CHECK(advice->deathShown);
}

TEST_CASE("Legends portal rollback restores party waits, charge and canceled departures",
          "[legends][rollback][portal][assets]") {
    const auto assets = test::dataDirectory().parent_path() / "assets";
    std::filesystem::path directory;
    formats::LegendsMap map;
    const auto platform = GENERATE(LegendsPlatform::N64, LegendsPlatform::Dreamcast);
    CAPTURE(platform);
    if (platform == LegendsPlatform::N64) {
        directory = assets / "n64/extracted/levels/tower2";
        if (!std::filesystem::is_regular_file(directory / "worlds.wad")) {
            SKIP("Native N64 extraction is not installed");
        }
        map = formats::LegendsMap::parseN64(readFile(directory / "worlds.wad"),
                                            readFile(directory / "objects.wad"),
                                            readFile(directory / "ipr.rom"));
    } else {
        directory = assets / "dreamcast/extracted/native/levels/levelt1";
        if (!std::filesystem::is_regular_file(directory / "worlds.rom")) {
            SKIP("Dreamcast extraction is not installed");
        }
        const auto objects = readFile(directory / "objects.rom");
        map = formats::LegendsMap::parseDreamcast(readFile(directory / "worlds.rom"), objects);
        map.textures =
            formats::decodeLegendsDreamcastTextures(objects, readFile(directory / "textures.rom"));
    }
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, platform, directory, map, 2);
    REQUIRE(adapter);
    Vec3 pad{0};
    const std::string destination = platform == LegendsPlatform::N64 ? "mount1" : "levelb1";
    if (platform == LegendsPlatform::N64) {
        const auto pads = adapter->portals();
        const auto found = std::ranges::find(pads, destination, &formats::LegendsN64Portal::map);
        REQUIRE(found != pads.end());
        pad = found->position;
    } else {
        const auto pads = adapter->dreamcastPortals();
        const auto found = std::ranges::find(pads, destination, &LegendsDreamcastPortal::map);
        REQUIRE(found != pads.end());
        pad = found->position;
    }
    LegendsLevel level(device, map, std::move(adapter), directory, test::dataDirectory());
    level.setOnlineSimulation(true);
    const auto digest = [&] {
        NativeStateDigest hash;
        REQUIRE(level.appendImportedDigest(hash));
        return hash.finish();
    };
    PlayerActor on;
    PlayerActor off;
    on.spawn(0, CharacterSave{}, nullptr, pad, 0);
    off.spawn(1, CharacterSave{}, nullptr, pad + Vec3{12, 0, 0}, 0);
    std::array<PlayerActor*, 2> party{&on, &off};
    const auto tick = [&] {
        level.capturePresentation();
        level.update(1.0f / 60, false);
        level.updateParty(party, 1.0f / 60, false);
    };
    tick();
    REQUIRE(level.exitUnder(0));
    REQUIRE(level.exitUnder(0)->waiting);
    const auto waiting = digest();
    std::shared_ptr<ImportedLevel::Memento> saved;
    level.saveLocal(saved);
    REQUIRE(saved);
    off.place(pad);
    const auto depart = [&] {
        s32 ticks = 0;
        while (!level.travelRequested() && ticks < 300) {
            tick();
            ++ticks;
        }
        REQUIRE(level.destination() == destination);
        return ticks;
    };
    const auto elapsed = depart();
    REQUIRE(elapsed > 0);
    const auto departed = digest();
    CHECK(departed != waiting);
    REQUIRE(level.cancelDeparture());
    tick();
    REQUIRE_FALSE(level.travelRequested());
    REQUIRE(level.restoreLocal(*saved));
    REQUIRE_FALSE(level.travelRequested());
    REQUIRE(level.exitUnder(0));
    CHECK(level.exitUnder(0)->waiting);
    CHECK(digest() == waiting);
    CHECK(depart() == elapsed);
    CHECK(digest() == departed);
}

} // namespace
