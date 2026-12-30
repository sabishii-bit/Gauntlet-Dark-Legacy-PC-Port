#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/SeededRunBuilder.h"
#include "engine/addons/lane/LaneTail.h"
#include "engine/addons/lane/LaneTailBuilder.h"
#include "engine/addons/lane/LaneTailCorpusFactory.h"
#include "engine/addons/lane/LaneTailFormatBuilder.h"
#include "engine/addons/lane/LaneTailMutationStrategy.h"
#include "engine/addons/package/PackageMutantIterator.h"
#include "engine/addons/package/PackageMutationStrategy.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::LaneTailCorpusFactory;
using test::LaneTailFormatBuilder;
using test::LaneTailMutationStrategy;
using test::MutationDice;
using test::PackageMutantIterator;
using test::SeededRun;

namespace {

using AcceptedCounts = std::array<u32, SeededRun::kSeeds>;

constexpr usize kBases = 3;
constexpr usize kMostTold = 10;
constexpr u32 kRolls = 1'000;

constexpr std::array<AcceptedCounts, kBases> kAcceptedMutants{{
    {809, 797, 795, 801, 777, 742, 827, 749},
    {825, 856, 838, 811, 812, 802, 821, 855},
    {644, 635, 657, 650, 675, 640, 669, 681},
}};

std::vector<std::string> none() {
    return {};
}

std::array<std::string, kBases> bases() {
    return {std::string(LaneTailCorpusFactory::kPlainLine),
            LaneTailCorpusFactory::longestFormedLine(),
            std::string(LaneTailCorpusFactory::kCritterLine)};
}

LaneTailReading readingOf(std::string_view line) {
    return LaneTailBuilder::read(LaneTailCorpusFactory::bytesOf(line));
}

bool isInsideTheBounds(const LaneTail& tail) {
    return std::ranges::all_of(
               tail.point, [](s32 coordinate) { return std::abs(coordinate) <= 655'360'000; }) &&
           tail.yaw >= 0 && tail.yaw <= 3'599'999 && tail.addon <= 7 && tail.source <= 256;
}

bool isMisread(std::string_view line, const LaneTailReading& reading) {
    if (reading.fault == LaneTailFault::None) {
        return !isInsideTheBounds(reading.tail) ||
               !LaneTailFormatBuilder::spells(line, reading.tail);
    }
    return reading.fault == LaneTailFault::Internal;
}

std::set<std::string> changesOf(std::string_view line, std::string_view name) {
    std::set<std::string> changes;
    for (u32 seed = 0; seed < kRolls; ++seed) {
        MutationDice dice(seed);
        std::string changed(line);
        LaneTailMutationStrategy::named(name).change(changed, dice);
        changes.insert(changed);
    }
    return changes;
}

} // namespace

TEST_CASE("each mutant of a line is refused or accepted soundly", "[addons][lane][mutation]") {
    const SeededRun run = test::SeededRunBuilder::ofThisProcess();
    std::array<AcceptedCounts, kBases> accepted{};
    std::vector<std::string> told;
    usize misread = 0;
    u32 base = 0;
    for (const std::string& line : bases()) {
        CHECK(readingOf(line).fault == LaneTailFault::None);
        for (u32 seed = 1; seed <= SeededRun::kSeeds; ++seed) {
            for (u32 number = 0; number < run.mutants; ++number) {
                MutationDice dice(PackageMutantIterator::diceSeed(
                    {.seed = seed, .base = base, .ownSeed = run.ownSeed}, number));
                const LaneTailMutationStrategy& mutation = LaneTailMutationStrategy::picked(dice);
                std::string mutant = line;
                mutation.change(mutant, dice);
                const LaneTailReading reading = readingOf(mutant);
                accepted.at(base).at(seed - 1) += reading.fault == LaneTailFault::None ? 1U : 0U;
                if (!isMisread(mutant, reading)) {
                    continue;
                }
                ++misread;
                if (told.size() < kMostTold) {
                    told.push_back(std::format("seed {}, mutant {}, base {}, own seed {}, {}: {}",
                                               seed, number, base, run.ownSeed, mutation.name,
                                               mutant));
                }
            }
        }
        ++base;
    }
    CHECK(told == none());
    CHECK(misread == 0);
    if (run.pinned) {
        CHECK(accepted == kAcceptedMutants);
    }
}

TEST_CASE("each change of a line does what its name says", "[addons][lane][mutation]") {
    CHECK(changesOf("ab", "delete-byte") == std::set<std::string>{"a", "b"});
    CHECK(changesOf("ab", "double-byte") == std::set<std::string>{"aab", "abb"});
    CHECK(changesOf("a bc d", "exchange-words") ==
          std::set<std::string>{"bc a d", "d bc a", "a d bc"});
    CHECK(changesOf("0", "flip-bit") ==
          std::set<std::string>{"1", "2", "4", "8", " ", "\x10", "p", "\xB0"});
    CHECK(changesOf("0", "replace-byte").size() > 200);

    std::set<std::string> inserted;
    for (const char character : std::string_view(" -0123456789ABYZabnpstwy")) {
        inserted.insert(std::format("{}#", character));
        inserted.insert(std::format("#{}", character));
    }
    CHECK(changesOf("#", "insert-byte") == inserted);

    std::set<std::string> placed;
    for (const std::string_view number : LaneTailMutationStrategy::boundaryNumbers()) {
        placed.insert(std::format("{} b", number));
        placed.insert(std::format("a {}", number));
    }
    CHECK(placed.size() == 44);
    CHECK(changesOf("a b", "place-boundary-number") == placed);
}

TEST_CASE("each change of a line is picked as often as the others", "[addons][lane][mutation]") {
    std::map<std::string_view, u32> picked;
    for (u32 seed = 0; seed < kRolls; ++seed) {
        MutationDice dice(seed);
        ++picked[LaneTailMutationStrategy::picked(dice).name];
    }
    CHECK(LaneTailMutationStrategy::all().size() == 7);
    CHECK(picked.size() == 7);
    for (const LaneTailMutationStrategy& mutation : LaneTailMutationStrategy::all()) {
        CAPTURE(mutation.name);
        CHECK(picked[mutation.name] > kRolls / 14);
        CHECK(&LaneTailMutationStrategy::named(mutation.name) == &mutation);
    }
    CHECK_THROWS_AS(LaneTailMutationStrategy::named("none"), std::logic_error);
}
