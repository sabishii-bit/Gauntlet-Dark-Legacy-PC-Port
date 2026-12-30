#include <algorithm>
#include <format>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/Sha256.h"

#include "game/console/SpawnLineCorpusFactory.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/SharedConsoleWords.h"

namespace {

using namespace gdl;
using test::SpawnLineCorpusFactory;

struct Reading {
    std::string_view line;
    std::string_view answer;
};

constexpr usize kLineCount = 58'734;
constexpr std::string_view kAnswersDigest =
    "c88d36e3c8dc3db0fd3d7c20cd86e36c67009312bafc5be20df78b165ae59422";
constexpr std::string_view kUsage =
    "!spawn <enemy> [tier] [count] [map]            so many of the swarm's kind, at a tier\\n"
    "spawn generator <enemy>|special [tier] [map]  a generator breeding that kind, or the "
    "temple's or underworld's mixed brood\\n"
    "spawn golem|general|gargoyle [form] [map]     a great one; a gargoyle's form is eagl, lion "
    "or serp\\n"
    "spawn item <name>                             a pickup of this level, by its record\\n"
    "spawn object <name> [map]                     a copy of a level's object\\n"
    "A map (E2) brings the kind's voices, a great one's costume or the object from that level; "
    "list enemies, critters, items and objects name what there is.";
constexpr std::string_view kTier = "!A tier is 1 to 3";
constexpr std::string_view kCount = "!A count is 1 to 20";
constexpr std::string_view kCritter = "!A critter is a golem, a general or a gargoyle";
constexpr std::string_view kGargoyle =
    "!A gargoyle is an eagl, a lion or a serp, then a map at most";

void checkReadings(const std::vector<Reading>& readings) {
    for (const Reading& reading : readings) {
        CAPTURE(reading.line);
        CHECK(SpawnLineCorpusFactory::answerTo(reading.line) == reading.answer);
    }
}

usize wordsOf(std::string_view line) {
    return game::splitConsoleWords(line).size();
}

} // namespace

TEST_CASE("every reading of spawn answers as it does today", "[dev-console][commands]") {
    const std::vector<std::string> lines = SpawnLineCorpusFactory::lines();
    CHECK(lines.size() == kLineCount);
    CHECK(std::set<std::string_view>(lines.begin(), lines.end()).size() == lines.size());
    std::vector<u8> answers;
    for (const std::string& line : lines) {
        const std::string answer = SpawnLineCorpusFactory::answerTo(line);
        answers.insert(answers.end(), answer.begin(), answer.end());
        answers.push_back('\n');
    }
    CHECK(static_cast<usize>(std::ranges::count(answers, u8{'\n'})) == lines.size());
    Sha256 digest;
    digest.update(answers);
    CHECK(digest.hex() == kAnswersDigest);
}

TEST_CASE("the readings of spawn that a person meets are spelled out", "[dev-console][commands]") {
    SECTION("an enemy") {
        checkReadings({
            {"spawn gru", "enemy|GRU|-|-|-|1|1|-|GRU"},
            {"spawn GRU 3 20", "enemy|GRU|-|-|-|3|20|-|GRU"},
            {"  spawn  gru  2  ", "enemy|GRU|-|-|-|2|1|-|GRU"},
            {"spawn enemy GRU", "enemy|GRU|-|-|-|1|1|-|GRU"},
            {"spawn Enemy GRU 2 6 e1", "enemy|GRU|-|-|-|2|6|E1|GRU"},
            {"spawn enemy GRU e1", "enemy|GRU|-|-|-|1|1|E1|GRU"},
            {"spawn enemy GRU x", "enemy|GRU|-|-|-|1|1|X|GRU"},
            {"spawn enemy DEATH 3", "enemy|DEATH|-|-|-|3|1|-|DEATH"},
            {"spawn it", "enemy|IT|-|-|-|1|1|-|IT"},
            {"spawn enemy GRU -1", kTier},
            {"spawn enemy GRU 0", kTier},
            {"spawn enemy GRU 4", kTier},
            {"spawn enemy GRU 4 21", kTier},
            {"spawn enemy GRU 1 0", kCount},
            {"spawn enemy GRU 1 21", kCount},
            {"spawn enemy GRU 1 2 3", kUsage},
            {"spawn enemy GRU e1 2", kUsage},
            {"spawn enemy GRU 1 1 e1 spare", kUsage},
            {"spawn enemy golem", "!No enemy kind named GOLEM; list enemies names them"},
            {"spawn enemy special", "!No enemy kind named SPECIAL; list enemies names them"},
            {"spawn enemy nobody 4", "!No enemy kind named NOBODY; list enemies names them"},
        });
    }
    SECTION("a great one") {
        checkReadings({
            {"spawn golem", "critter|-|golem|-|-|1|1|-|golem"},
            {"spawn critter Golem e1", "critter|-|golem|-|-|1|1|E1|golem"},
            {"spawn critter golem 2", "critter|-|golem|-|-|1|1|2|golem"},
            {"spawn Critter general", "critter|-|general|-|-|1|1|-|general"},
            {"spawn general Z99", "critter|-|general|-|-|1|1|Z99|general"},
            {"spawn gargoyle", "critter|-|gargoyle|GAR_EAGL|-|1|1|-|gargoyle"},
            {"spawn critter gargoyle eagl", "critter|-|gargoyle|GAR_EAGL|-|1|1|-|gargoyle"},
            {"spawn gargoyle Lion", "critter|-|gargoyle|GAR_LION|-|1|1|-|gargoyle"},
            {"spawn critter gargoyle serp e1", "critter|-|gargoyle|GAR_SERP|-|1|1|E1|gargoyle"},
            {"spawn gargoyle bat", "critter|-|gargoyle|GAR_EAGL|-|1|1|BAT|gargoyle"},
            {"spawn golem e1 spare", kUsage},
            {"spawn gargoyle lion e1 spare", kGargoyle},
            {"spawn critter gru", kCritter},
        });
    }
    SECTION("a generator") {
        checkReadings({
            {"spawn generator GRU", "generator|GRU|-|-|-|1|1|-|GRU"},
            {"spawn Generator gru 3 e1", "generator|GRU|-|-|-|3|1|E1|GRU"},
            {"spawn generator special", "generator|-|-|-|brood|1|1|-|SPECIAL"},
            {"spawn generator SPECIAL 2 e1", "generator|-|-|-|brood|2|1|E1|SPECIAL"},
            {"spawn generator GRU 0", kTier},
            {"spawn generator special 4", kTier},
            {"spawn generator GRU 1 1", kUsage},
            {"spawn generator golem",
             "!No enemy kind named GOLEM for a generator; list enemies names them"},
        });
    }
    SECTION("an item, an object and a thing without a category") {
        checkReadings({
            {"spawn item TIN_CUP", "item|-|-|-|-|1|1|-|TIN_CUP"},
            {"spawn Pickup tin_cup", "item|-|-|-|-|1|1|-|TIN_CUP"},
            {"spawn item TIN_CUP e1", "item|-|-|-|-|1|1|E1|TIN_CUP"},
            {"spawn item q7 Old_Bell", "item|-|-|-|-|1|1|Q7|OLD_BELL"},
            {"spawn item TIN_CUP e1 spare", kUsage},
            {"spawn object Old_Bell", "object|-|-|-|-|1|1|-|OLD_BELL"},
            {"spawn Object mill_wheel#3 Z99", "object|-|-|-|-|1|1|Z99|MILL_WHEEL#3"},
            {"spawn object e1 Old_Bell", "object|-|-|-|-|1|1|E1|OLD_BELL"},
            {"spawn object q7 e1", "object|-|-|-|-|1|1|E1|Q7"},
            {"spawn object GRU 2", "object|-|-|-|-|1|1|2|GRU"},
            {"spawn object Old_Bell 1 e1", kUsage},
            {"spawn TIN_CUP", "thing|-|-|-|-|1|1|-|TIN_CUP"},
            {"spawn TIN_CUP e1", "thing|-|-|-|-|1|1|E1|TIN_CUP"},
            {"spawn e1 TIN_CUP", "thing|-|-|-|-|1|1|E1|TIN_CUP"},
            {"spawn special", "thing|-|-|-|-|1|1|-|SPECIAL"},
            {"spawn nobody", "thing|-|-|-|-|1|1|-|NOBODY"},
            {"spawn TIN_CUP 2 3", kUsage},
        });
    }
    SECTION("no name at all") {
        checkReadings({
            {"spawn", kUsage},
            {"spawn enemy", kUsage},
            {"spawn critter", kUsage},
            {"spawn generator", kUsage},
            {"spawn item", kUsage},
            {"spawn pickup", kUsage},
            {"spawn object", kUsage},
        });
    }
}

TEST_CASE("spawn refuses what an add-on's line carries", "[dev-console][commands]") {
    for (const Reading& body : {
             Reading{"spawn enemy GRU 1 6", kUsage},
             Reading{"spawn enemy GRU 1 6 E1", kUsage},
             Reading{"spawn critter golem", kUsage},
             Reading{"spawn critter golem E1", kUsage},
             Reading{"spawn critter general", kUsage},
             Reading{"spawn critter general E1", kUsage},
             Reading{"spawn critter gargoyle LION", kGargoyle},
             Reading{"spawn critter gargoyle LION E1", kGargoyle},
             Reading{"spawn generator GRU 2", kUsage},
             Reading{"spawn generator GRU 2 E1", kUsage},
             Reading{"spawn generator SPECIAL 2", kUsage},
             Reading{"spawn generator SPECIAL 2 E1", kUsage},
             Reading{"spawn item TIN_CUP", kUsage},
             Reading{"spawn object OLD_BELL E1", kUsage},
             Reading{"spawn enemy NOBODY 1 6",
                     "!No enemy kind named NOBODY; list enemies names them"},
             Reading{"spawn generator NOBODY 2",
                     "!No enemy kind named NOBODY for a generator; list enemies names them"},
         }) {
        const std::string line = std::format("{} at 125000 0 -400000 900000 by 0 3 0", body.line);
        CAPTURE(line);
        CHECK(SpawnLineCorpusFactory::answerTo(line) == body.answer);
    }
}

TEST_CASE("no accepted reading of spawn is as long as the shortest line with a tail",
          "[dev-console][commands]") {
    usize longest = 0;
    usize accepted = 0;
    for (const std::string& line : SpawnLineCorpusFactory::lines()) {
        if (!SpawnLineCorpusFactory::answerTo(line).starts_with('!')) {
            longest = std::max(longest, wordsOf(line));
            ++accepted;
        }
    }
    CHECK(accepted > 0);
    CHECK(longest == 6);
    CHECK(wordsOf("spawn item TIN_CUP at 0 0 0 0 by 0 0 0") == 12);
}

TEST_CASE("no accepted reading of spawn has a placement's tail, and none is accepted with one",
          "[dev-console][commands][placement-tail]") {
    usize accepted = 0;
    usize tailed = 0;
    usize untailed = 0;
    usize acceptedWithTail = 0;
    for (const std::string& line : SpawnLineCorpusFactory::lines()) {
        if (SpawnLineCorpusFactory::answerTo(line).starts_with('!')) {
            continue;
        }
        ++accepted;
        tailed += game::ConsoleAction{0, line}.hasPlacementTail() ? 1 : 0;
        const std::string longer = line + " at 125000 0 -400000 900000 by 0 3 0";
        untailed += game::ConsoleAction{0, longer}.hasPlacementTail() ? 0 : 1;
        acceptedWithTail += SpawnLineCorpusFactory::answerTo(longer).starts_with('!') ? 0 : 1;
    }
    CHECK(accepted > 0);
    CHECK(tailed == 0);
    CHECK(untailed == 0);
    CHECK(acceptedWithTail == 0);
}
