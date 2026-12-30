#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/io/Sha256.h"
#include "engine/math/Math.h"
#include "engine/math/PortableMath.h"

#include "game/console/ConsoleReach.h"
#include "game/console/ConsoleUsage.h"
#include "game/console/ConsoleWords.h"
#include "game/console/GiftRequest.h"
#include "game/console/GotoRequest.h"
#include "game/console/SpawnRequest.h"
#include "game/critters/Critters.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/Generators.h"
#include "game/level/LevelCatalog.h"
#include "game/level/PlacedItems.h"
#include "game/level/SpawnedObjects.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/SharedConsoleWords.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PlacementStageFixture.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/SharedConsoleVerbs.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Play = PlayScene::ConsolePlay;
using Kind = ConsoleRefusal::Kind;
using Reach = gdl::Expected<ConsoleReach, ConsoleRefusal>;

constexpr std::string_view kLegendsOffline = "Previews and local paths are offline only.";

const SharedConsoleVerb& verbNamed(std::string_view name) {
    const SharedConsoleVerb* verb = sharedConsoleVerb(name);
    REQUIRE(verb != nullptr);
    return *verb;
}

/** How every peer judges `line` before it is sent, its first word naming the verb. */
Reach checked(std::string_view line) {
    const std::vector<std::string> words = splitConsoleWords(line);
    REQUIRE_FALSE(words.empty());
    return verbNamed(words.front())
        .check(std::span<const std::string>{words}.subspan(1), Play::Shared);
}

/** Where `line` runs, which it must be admitted to do. */
ConsoleReach reachOf(std::string_view line) {
    const Reach reach = checked(line);
    REQUIRE(reach);
    return *reach;
}

/** Why `line` is refused, which it must be. */
ConsoleRefusal refusalOf(std::string_view line) {
    const Reach reach = checked(line);
    REQUIRE_FALSE(reach);
    return reach.error();
}

/** The help line a verb's forms and tail make: the forms joined by ", " and a last " or ". */
std::string summaryOf(const SharedConsoleVerb& verb) {
    const std::vector<std::string_view> forms = verb.summaryForms();
    if (forms.empty()) {
        return std::string(verb.summaryTail());
    }
    std::string text;
    for (usize i = 0; i < forms.size(); ++i) {
        text += i == 0 ? "" : (i + 1 == forms.size() ? " or " : ", ");
        text += forms[i];
    }
    return std::format("{}: {}", text, verb.summaryTail());
}

/** The usage a verb's rows and note make. */
std::string usageOf(const SharedConsoleVerb& verb) {
    const std::vector<std::pair<std::string, std::string>> rows = verb.usageRows();
    const std::vector<std::pair<std::string_view, std::string_view>> views(rows.begin(),
                                                                           rows.end());
    const std::array<std::string_view, 1> notes{verb.usageNote()};
    return consoleUsage(views, notes);
}

TEST_CASE("the scene's verbs are the wire's words", "[online-console][console-input]") {
    const auto verbs = sharedConsoleVerbs();
    REQUIRE(verbs.size() == kSharedConsoleWords.size());
    for (usize i = 0; i < verbs.size(); ++i) {
        const SharedConsoleWord& word = kSharedConsoleWords[i];
        CAPTURE(word.name);
        CHECK(verbs[i]->name() == word.name);
        CHECK(sharedConsoleVerb(word.name) == verbs[i]);
        CHECK(ConsoleAction{0, std::string(word.name)}.valid());
        // Only a local form is judged to run here, and the wire never carries one.
        const std::vector<std::string> local =
            word.localForm.empty() ? std::vector<std::string>{}
                                   : std::vector<std::string>{std::string(word.localForm)};
        const Reach reach = verbs[i]->check(local, Play::Shared);
        CHECK((reach && *reach == ConsoleReach::Local) == !word.localForm.empty());
        if (!word.localForm.empty()) {
            CHECK_FALSE(ConsoleAction{0, std::format("{} {}", word.name, word.localForm)}.valid());
        }
    }
    CHECK(sharedConsoleVerb("help") == nullptr);
    CHECK(sharedConsoleVerb("GOD") == nullptr);
}

TEST_CASE("every peer judges a verb's words alike before they are sent",
          "[online-console][console-input]") {
    // A verb that reads no words is refused any, by its name.
    for (const std::string_view name : {"god", "notarget", "noclip", "suicide", "unlock_tower"}) {
        CAPTURE(name);
        CHECK_FALSE(verbNamed(name).takesArguments());
        CHECK(reachOf(name) == ConsoleReach::Shared);
        CHECK(refusalOf(std::format("{} x", name)) ==
              ConsoleRefusal{.kind = Kind::Message, .text = std::format("Usage: {}", name)});
        CHECK(verbNamed(name).offlineOnlyRefusal().empty());
    }
    // get: its usage, an item it does not know, and info kept local.
    CHECK(verbNamed("get").takesArguments());
    CHECK(refusalOf("get") == ConsoleRefusal{.kind = Kind::Usage, .text = giftUsage()});
    CHECK(refusalOf("get banana") ==
          ConsoleRefusal{.kind = Kind::Message,
                         .text = "No item named banana; list items names them"});
    CHECK(reachOf("get gold 5") == ConsoleReach::Shared);
    CHECK(reachOf("get info") == ConsoleReach::Local);
    CHECK(reachOf("get info enemy#3") == ConsoleReach::Local);
    CHECK(refusalOf("goto") == ConsoleRefusal{.kind = Kind::Usage, .text = sharedGotoUsage()});
    CHECK(refusalOf("goto 1 2") == ConsoleRefusal{.kind = Kind::Usage, .text = sharedGotoUsage()});
    CHECK(refusalOf("goto n64 1 2 3") ==
          ConsoleRefusal{.kind = Kind::Usage, .text = sharedGotoUsage()});
    CHECK(reachOf("goto lab") == ConsoleReach::Shared);
    CHECK(reachOf("goto back") == ConsoleReach::Shared);
    CHECK(reachOf("goto n64 castle1") == ConsoleReach::Shared);
    CHECK(reachOf("goto dc levelb1") == ConsoleReach::Shared);
    CHECK(reachOf("goto mount1 preview") == ConsoleReach::OfflineOnly);
    CHECK(reachOf("goto n64 ../tower2") == ConsoleReach::OfflineOnly);
    CHECK(verbNamed("goto").offlineOnlyRefusal() == kLegendsOffline);
    CHECK(reachOf("goto G1") == ConsoleReach::Shared);
    CHECK(reachOf("goto 1 2 3") == ConsoleReach::Shared);
    CHECK(reachOf("goto Z9 1 2 3") == ConsoleReach::Shared);
    // spawn: its usage, and the words it reads but refuses.
    CHECK(refusalOf("spawn") == ConsoleRefusal{.kind = Kind::Usage, .text = spawnUsage()});
    CHECK(refusalOf("spawn gru 4") ==
          ConsoleRefusal{.kind = Kind::Message, .text = "A tier is 1 to 3"});
    CHECK(reachOf("spawn gru 2 3") == ConsoleReach::Shared);
    CHECK(verbNamed("spawn").offlineOnlyRefusal().empty());
}

TEST_CASE("offline play sends the words a verb reads none of, and judges the rest alike",
          "[online-console][console-input]") {
    const auto offline = [](std::string_view line) {
        const std::vector<std::string> words = splitConsoleWords(line);
        REQUIRE_FALSE(words.empty());
        return verbNamed(words.front())
            .check(std::span<const std::string>{words}.subspan(1), Play::Offline);
    };
    for (const std::string_view name : {"god", "notarget", "noclip", "suicide", "unlock_tower"}) {
        CAPTURE(name);
        for (const std::string& line : {std::string(name), std::format("{} x", name)}) {
            const Reach reach = offline(line);
            REQUIRE(reach);
            CHECK(*reach == ConsoleReach::Shared);
        }
    }
    for (const std::string_view line :
         {"get", "get banana", "get gold 5", "get info", "goto", "goto 1 2", "goto lab", "goto G1",
          "spawn", "spawn gru 4", "spawn gru 2 3"}) {
        CAPTURE(line);
        const Reach reach = offline(line);
        const Reach shared = checked(line);
        REQUIRE(reach.has_value() == shared.has_value());
        if (reach) {
            CHECK(*reach == *shared);
        } else {
            CHECK(reach.error() == shared.error());
        }
    }
}

TEST_CASE("console places and flights stay finite and within a million of the origin",
          "[online-console][console-input]") {
    constexpr f32 kFarthest = 1.0e6f;
    constexpr f32 kInfinity = std::numeric_limits<f32>::infinity();
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    const f32 beyond = std::nextafter(kFarthest, kInfinity);
    CHECK(consolePointInRange(Vec3{0.0f}));
    CHECK(consolePointInRange(Vec3{kFarthest}));
    CHECK(consolePointInRange(Vec3{-kFarthest}));
    CHECK(consolePointInRange(Vec3{kFarthest, -kFarthest, kFarthest}));
    for (s32 axis = 0; axis < 3; ++axis) {
        CAPTURE(axis);
        for (const f32 outside : {beyond, -beyond, nan, kInfinity, -kInfinity}) {
            CAPTURE(outside);
            Vec3 point{0.0f};
            point[axis] = outside;
            CHECK_FALSE(consolePointInRange(point));
        }
    }
}

TEST_CASE("each verb's help reads as the console's", "[dev-console][online-console]") {
    struct Help {
        std::string_view name;
        std::string_view summary;
    };
    // goto names its own forms; the Legends maps' form adds its own where it is listed.
    constexpr std::array<Help, 8> kHelp{
        {{"goto", "<map> [x y z] or x y z: brings the party there"},
         {"unlock_tower", "opens every wing and portal of the tower"},
         {"get", "<item> [amount], exp <points> or level <level>: for you"},
         {"spawn", "stands enemies, great ones, generators, pickups or objects before you; spawn "
                   "alone says how"},
         {"suicide", "fells everyone standing"},
         {"notarget", "the enemies stop seeing you, or see you again"},
         {"god", "nothing harms you, or everything does again"},
         {"noclip", "flies you through everything, or sets you down again"}}};
    for (const Help& help : kHelp) {
        CAPTURE(help.name);
        CHECK(summaryOf(verbNamed(help.name)) == help.summary);
    }
    CHECK(usageOf(verbNamed("get")) == giftUsage());
    CHECK(usageOf(verbNamed("spawn")) == spawnUsage());
    const std::vector<std::pair<std::string, std::string>> gotoRows(GotoRequest::kUsageRows.begin(),
                                                                    GotoRequest::kUsageRows.end());
    CHECK(verbNamed("goto").usageRows() == gotoRows);
    CHECK(verbNamed("goto").usageNote().empty());
    for (const std::string_view name : {"god", "notarget", "noclip", "suicide", "unlock_tower"}) {
        CAPTURE(name);
        CHECK(verbNamed(name).usageRows().empty());
        CHECK(verbNamed(name).usageNote().empty());
    }
    // goto offers the tower for its first word, then the catalogue's levels; nothing else
    // offers a word.
    const LevelCatalog levels;
    const std::vector<std::string> typing{""};
    const std::vector<std::string> second{"G1", ""};
    const ConsoleWords first = verbNamed("goto").words(typing, levels);
    CHECK(first.keywords == std::vector<std::string>{"tower"});
    CHECK(first.names.empty());
    const ConsoleWords after = verbNamed("goto").words(second, levels);
    CHECK(after.keywords.empty());
    CHECK(after.names.empty());
    for (const SharedConsoleVerb* verb : sharedConsoleVerbs()) {
        if (verb->name() != "goto") {
            CAPTURE(verb->name());
            const ConsoleWords none = verb->words(typing, levels);
            CHECK(none.keywords.empty());
            CHECK(none.names.empty());
        }
    }
}

struct SpawnAnswer {
    std::string_view line;
    std::string_view offline;
    std::string_view shared;
    u32 stood = 0;
};

std::string spawned(test::PlacementStageFixture& fixture, Play play, s32 seat,
                    std::string_view line) {
    const std::vector<std::string> words = splitConsoleWords(line);
    ConsoleStageFacade stage = fixture.stage(play);
    return verbNamed("spawn").apply(stage, seat, std::span<const std::string>{words}.subspan(1));
}

void checkSpawnAnswers(Play play, std::string_view scratchName) {
    constexpr s32 kTypist = 1;
    const bool offline = play == Play::Offline;
    const auto fixture = std::make_unique<test::PlacementStageFixture>(scratchName);
    CHECK(spawned(*fixture, play, kTypist, "spawn gru") == "Nobody is in to spawn before.");
    CHECK(spawned(*fixture, play, kTypist, "spawn gru 4") == "Nobody is in to spawn before.");
    fixture->seat(kTypist, Vec3{0}, 0);
    constexpr std::array kAnswers{
        SpawnAnswer{"spawn gru 4", "A tier is 1 to 3", "A tier is 1 to 3"},
        SpawnAnswer{"spawn gru 1 Z9", "No map named Z9; list maps names them", "No map named Z9"},
        SpawnAnswer{"spawn gru 2 3", "Spawned 3 GRU at tier 2", "Spawned 3 GRU at tier 2", 3},
        SpawnAnswer{"spawn gru 2 2 G1", "Spawned 2 GRU at tier 2", "Spawned 2 GRU at tier 2", 2},
        SpawnAnswer{"spawn gru 1 1 E1", "(E1 lends no voices)\nSpawned 1 GRU at tier 1",
                    "Spawned 1 GRU at tier 1", 1},
        SpawnAnswer{"spawn rat 1 1 E1", "No room for RAT here, or its kind is missing",
                    "Spawned 0 RAT at tier 1"},
        SpawnAnswer{"spawn golem", "No room for a golem here, or its kind is missing",
                    "No room or artwork for golem"},
        SpawnAnswer{"spawn golem G1", "Spawned a golem", "Spawned a golem", 1},
        SpawnAnswer{"spawn general", "No room for a general here, or its kind is missing",
                    "No room or artwork for general"},
        SpawnAnswer{"spawn general G1", "Spawned a general", "Spawned a general", 1},
        SpawnAnswer{"spawn gargoyle serp", "No room for a GAR_SERP here, or its kind is missing",
                    "No room or artwork for gargoyle"},
        SpawnAnswer{"spawn gargoyle lion", "Spawned a GAR_LION", "Spawned a gargoyle", 1},
        SpawnAnswer{"spawn generator gru 2", "Stood a tier 2 GRU generator",
                    "Stood a tier 2 GRU generator", 1},
        SpawnAnswer{"spawn generator gru 1 E1",
                    "(E1 lends no voices)\nStood a tier 1 GRU generator",
                    "Stood a tier 1 GRU generator", 1},
        SpawnAnswer{"spawn generator rat 1 E1", "No RAT generator could stand here",
                    "No RAT generator could stand here"},
        SpawnAnswer{
            "spawn generator special",
            "A mixed brood is the temple's (E) or the underworld's (F); name a map of either",
            "A mixed brood needs a Temple (E) or Underworld (F) map."},
        SpawnAnswer{
            "spawn generator special 1 G1",
            "A mixed brood is the temple's (E) or the underworld's (F); name a map of either",
            "A mixed brood needs a Temple (E) or Underworld (F) map."},
        SpawnAnswer{"spawn generator special 1 F1", "F1 lends no item archive",
                    "F1 lends no item archive"},
        SpawnAnswer{"spawn generator special 1 E1",
                    "(E1 lends no voices)\nE1 is not unpacked\nStood a tier 1 SPECIAL generator",
                    "Stood a tier 1 SPECIAL generator", 1},
        SpawnAnswer{"spawn item bell", "Dropped BELL", "Dropped BELL", 1},
        SpawnAnswer{"spawn item bell G1",
                    "Pickups come from the level in play alone; name one without a map",
                    "Pickups come from the current level; omit the map."},
        SpawnAnswer{"spawn item body", "No pickup record named BODY here; list items names them",
                    "No pickup named BODY"},
        SpawnAnswer{"spawn bell", "Dropped BELL", "Dropped BELL", 1},
        SpawnAnswer{"spawn floor", "Stood FLOOR of TEST", "Stood FLOOR of TEST", 1},
        SpawnAnswer{"spawn object floor", "Stood FLOOR of TEST", "Stood FLOOR of TEST", 1},
        SpawnAnswer{"spawn object body G1", "Stood BODY of G1", "Stood BODY of G1", 1},
        SpawnAnswer{"spawn body G1", "Stood BODY of G1", "Stood BODY of G1", 1},
        SpawnAnswer{"spawn bell G1",
                    "Nothing named BELL in G1; list objects G1 names what there is",
                    "No object named BELL in G1"},
        SpawnAnswer{"spawn object body",
                    "Nothing named BODY in TEST; list objects TEST names what there is",
                    "No object named BODY in TEST"},
        SpawnAnswer{"spawn body",
                    "Nothing named BODY here; list items, objects, enemies or critters name "
                    "what there is",
                    "No object named BODY in TEST"}};
    u32 stood = 0;
    for (const SpawnAnswer& answer : kAnswers) {
        CAPTURE(answer.line);
        CHECK(spawned(*fixture, play, kTypist, answer.line) ==
              (offline ? answer.offline : answer.shared));
        stood += answer.stood;
        CHECK(fixture->parts.console.consoleSpawns() == stood);
    }
    while (fixture->parts.console.consoleSpawns() < ConsoleStageFacade::kMaximumConsoleSpawns) {
        fixture->parts.console.countSpawn();
    }
    CHECK(spawned(*fixture, play, kTypist, "spawn bell") ==
          (offline ? "Dropped BELL" : "The stage's console spawn limit is reached."));
}

TEST_CASE("spawn answers each thing it stood, lent or could not make in the words of its play",
          "[online-console][console-stage][console-placing]") {
    checkSpawnAnswers(Play::Offline, "spawn-answers-offline");
    checkSpawnAnswers(Play::Shared, "spawn-answers-shared");
}

TEST_CASE("a shared spawn stops its row where the stage's budget ends",
          "[online-console][console-stage][console-placing]") {
    constexpr u32 kLeft = 2;
    for (const Play play : {Play::Offline, Play::Shared}) {
        const auto fixture = std::make_unique<test::PlacementStageFixture>("spawn-budget");
        fixture->seat(0, Vec3{0}, 0);
        while (fixture->parts.console.consoleSpawns() + kLeft <
               ConsoleStageFacade::kMaximumConsoleSpawns) {
            fixture->parts.console.countSpawn();
        }
        CHECK(spawned(*fixture, play, 0, "spawn gru 1 5") ==
              (play == Play::Offline ? "Spawned 5 GRU at tier 1" : "Spawned 2 GRU at tier 1"));
    }
}

std::string bitsOf(const Vec3& place, f32 yaw) {
    return std::format("{:08x} {:08x} {:08x} {:08x}\n", std::bit_cast<u32>(place.x),
                       std::bit_cast<u32>(place.y), std::bit_cast<u32>(place.z),
                       std::bit_cast<u32>(yaw));
}

void checkPlacedAhead(const Vec3& place, const Vec3& spot) {
    CHECK(std::bit_cast<u32>(place.x) == std::bit_cast<u32>(spot.x));
    CHECK(std::bit_cast<u32>(place.z) == std::bit_cast<u32>(spot.z));
}

std::string typedPlaces(Play play, f32 yaw) {
    const auto fixture = std::make_unique<test::PlacementStageFixture>("spawn-four-facings");
    const Vec3 typist{12.3f, 0.7f, -7.1f};
    fixture->seat(0, typist, yaw);
    for (const std::string_view line :
         {"spawn gru 2 20", "spawn it", "spawn golem G1", "spawn general G1", "spawn gargoyle lion",
          "spawn generator gru", "spawn item bell", "spawn object floor", "spawn object body G1"}) {
        spawned(*fixture, play, 0, line);
    }
    const Vec3 ahead{portable::sin(yaw), 0.0f, portable::cos(yaw)};
    const auto spot = [&](s32 index) {
        return typist + ahead * (6.0f + 3.0f * static_cast<f32>(index));
    };
    std::string places;
    const Enemies& enemies = fixture->enemies();
    s32 stood = 0;
    for (s32 id = 0; id < enemies.most(); ++id) {
        if (const auto shown = enemies.presentation(id)) {
            CAPTURE(id);
            checkPlacedAhead(shown->position, spot(id % 20));
            CHECK(shown->position.y == 0);
            places += bitsOf(shown->position, enemies.yawOf(id));
            ++stood;
        }
    }
    CHECK(stood == 21);
    const Critters& critters = fixture->parts.combat.opponents().critters();
    REQUIRE(critters.count() == 3);
    for (s32 id = 0; id < 3; ++id) {
        CAPTURE(id);
        checkPlacedAhead(critters.positionOf(id), spot(0));
        places += bitsOf(critters.positionOf(id), critters.yawOf(id));
    }
    const Generators& generators = fixture->parts.combat.opponents().generators();
    REQUIRE(generators.count() == 1);
    checkPlacedAhead(generators.positionOf(0), spot(0));
    places += bitsOf(generators.positionOf(0), generators.boxOf(0).yaw);
    const PlacedItems& items = fixture->parts.world.placedItems();
    REQUIRE(items.size() == 1);
    checkPlacedAhead(items.item(0).position, spot(0));
    places += bitsOf(items.item(0).position, 0);
    const SpawnedObjects& objects = fixture->parts.console.objects();
    REQUIRE(objects.count() == 2);
    NativeStateDigest transforms;
    REQUIRE(objects.appendNativeDigest(transforms));
    for (const u8 byte : transforms.finish()) {
        places += std::format("{:02x}", byte);
    }
    return places + '\n';
}

TEST_CASE("typed placements keep their places and facings bit for bit in the four facings",
          "[online-console][console-stage][console-placing]") {
    constexpr std::string_view kPlacesDigest =
        "e9f3c1d038dfa91a7a31fb685c389b7d755ad43e25c2ab15bd39952d94bbd6de";
    for (const Play play : {Play::Offline, Play::Shared}) {
        std::string places;
        for (const f32 yaw : {0.0f, kHalfPi, kPi, -kHalfPi}) {
            CAPTURE(yaw);
            places += typedPlaces(play, yaw);
        }
        INFO(places);
        Sha256 digest;
        digest.update(std::vector<u8>(places.begin(), places.end()));
        CHECK(digest.hex() == kPlacesDigest);
    }
}

} // namespace
