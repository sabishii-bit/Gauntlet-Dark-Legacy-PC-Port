#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/lane/LaneTail.h"
#include "engine/addons/lane/LaneTailBuilder.h"
#include "engine/core/Types.h"
#include "engine/math/Mt19937.h"

#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementLineTextBuilder.h"

using namespace gdl;
using game::PlacementLine;
using game::PlacementLineBounds;
using game::PlacementLineTextBuilder;
using game::PlacementOrigin;
using game::PlacementThing;

namespace {

constexpr std::string_view kNameCharacters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
constexpr std::array<std::string_view, 3> kGargoyleForms{"EAGL", "LION", "SERP"};
constexpr s32 kFarthest = 655'360'000;
constexpr s32 kGreatestYaw = 3'599'999;
constexpr u32 kSeed = 20'261'230;
constexpr u32 kSeededLines = 10'000;
constexpr std::array kThings{PlacementThing::Enemy,     PlacementThing::Golem,
                             PlacementThing::General,   PlacementThing::Gargoyle,
                             PlacementThing::Generator, PlacementThing::Item,
                             PlacementThing::Object};

constexpr std::array<u8, 3> kTiers{1, 2, 3};
constexpr std::array<u8, 4> kCounts{1, 9, 10, 20};
constexpr std::array<s32, 5> kCoordinates{-kFarthest, -1, 0, 1, kFarthest};
constexpr std::array<s32, 3> kYaws{0, 1, kGreatestYaw};
constexpr std::array<u8, 2> kAddons{0, 7};
constexpr std::array<u16, 4> kSources{0, 1, 255, 256};
constexpr std::array<u16, 3> kSerials{0, 1, 65'535};

struct WrittenLine {
    PlacementLine line;
    std::string_view text;
};

struct AlteredLine {
    std::string_view name;
    PlacementLine line;
};

bool takesName(PlacementThing thing) {
    return thing != PlacementThing::Golem && thing != PlacementThing::General;
}

bool takesTier(PlacementThing thing) {
    return thing == PlacementThing::Enemy || thing == PlacementThing::Generator;
}

bool takesCount(PlacementThing thing) {
    return thing == PlacementThing::Enemy;
}

std::string plainNameOf(PlacementThing thing) {
    if (thing == PlacementThing::Gargoyle) {
        return "EAGL";
    }
    return takesName(thing) ? "GRU" : "";
}

std::string longestNameOf(PlacementThing thing) {
    const bool isFree = takesName(thing) && thing != PlacementThing::Gargoyle;
    return isFree ? std::string(PlacementLineBounds::kLongestName, 'N') : plainNameOf(thing);
}

PlacementLine lineOf(PlacementThing thing) {
    return PlacementLine{.thing = thing,
                         .name = plainNameOf(thing),
                         .map = thing == PlacementThing::Object ? "G1" : ""};
}

template <typename Alteration> PlacementLine altered(PlacementThing thing, Alteration alteration) {
    PlacementLine line = lineOf(thing);
    alteration(line);
    return line;
}

std::optional<std::string> textOf(const PlacementLine& line) {
    return PlacementLineTextBuilder::build(line);
}

LaneTailReading tailOf(std::string_view text) {
    const std::vector<u8> bytes(text.begin(), text.end());
    return LaneTailBuilder::read(bytes);
}

PlacementThing creatureOf(std::string_view word) {
    if (word == "gargoyle") {
        return PlacementThing::Gargoyle;
    }
    return word == "golem" ? PlacementThing::Golem : PlacementThing::General;
}

PlacementThing thingOf(std::string_view word) {
    if (word == "enemy") {
        return PlacementThing::Enemy;
    }
    if (word == "generator") {
        return PlacementThing::Generator;
    }
    return word == "item" ? PlacementThing::Item : PlacementThing::Object;
}

PlacementLine lineRead(const std::string& text, const LaneTail& tail) {
    std::istringstream words(text.substr(0, tail.bodyLength));
    std::string word;
    words >> word >> word;
    PlacementLine line;
    if (word == "critter") {
        words >> word;
        line.thing = creatureOf(word);
    } else {
        line.thing = thingOf(word);
    }
    u32 number = 0;
    if (takesName(line.thing)) {
        words >> line.name;
    }
    if (takesTier(line.thing)) {
        words >> number;
        line.tier = static_cast<u8>(number);
    }
    if (takesCount(line.thing)) {
        words >> number;
        line.count = static_cast<u8>(number);
    }
    words >> line.map;
    line.point = tail.point;
    line.yaw = tail.yaw;
    line.origin =
        PlacementOrigin{.addon = tail.addon, .source = tail.source, .serial = tail.serial};
    return line;
}

void requireSameAfterReading(const PlacementLine& line) {
    const std::string text = textOf(line).value_or("");
    CAPTURE(text);
    const LaneTailReading reading = tailOf(text);
    REQUIRE(reading.fault == LaneTailFault::None);
    const PlacementLine read = lineRead(text, reading.tail);
    REQUIRE(read == line);
    REQUIRE(textOf(read) == text);
}

std::vector<PlacementLine> bodiesAtTheBounds() {
    const std::string longestMap(PlacementLineBounds::kLongestMap, 'M');
    std::vector<PlacementLine> lines;
    for (const PlacementThing thing : kThings) {
        for (const std::string& name : {plainNameOf(thing), longestNameOf(thing)}) {
            for (const std::string& map : {std::string(), std::string("M"), longestMap}) {
                for (const u8 tier : kTiers) {
                    for (const u8 count : kCounts) {
                        lines.push_back(PlacementLine{
                            .thing = thing,
                            .name = name,
                            .tier = takesTier(thing) ? tier : u8{1},
                            .count = takesCount(thing) ? count : u8{1},
                            .map = map,
                        });
                    }
                }
            }
        }
    }
    std::erase_if(lines, [](const PlacementLine& line) {
        return (line.thing == PlacementThing::Item && !line.map.empty()) ||
               (line.thing == PlacementThing::Object && line.map.empty());
    });
    return lines;
}

class SeededLineFactory {
public:
    PlacementLine create() {
        const PlacementThing thing = kThings.at(below(kThings.size()));
        const bool hasMap =
            thing == PlacementThing::Object || (thing != PlacementThing::Item && below(2) == 1);
        return PlacementLine{
            .thing = thing,
            .name = nameOf(thing),
            .tier = takesTier(thing) ? upTo(PlacementLineBounds::kGreatestTier) : u8{1},
            .count = takesCount(thing) ? upTo(PlacementLineBounds::kGreatestCount) : u8{1},
            .map = hasMap ? word(PlacementLineBounds::kLongestMap) : "",
            .point = {coordinate(), coordinate(), coordinate()},
            .yaw = static_cast<s32>(below(kGreatestYaw + 1)),
            .origin = {.addon = static_cast<u8>(below(8)),
                       .source = static_cast<u16>(below(257)),
                       .serial = static_cast<u16>(below(65'536))},
        };
    }

private:
    u32 below(usize end) { return m_random() % static_cast<u32>(end); }

    std::string nameOf(PlacementThing thing) {
        if (thing == PlacementThing::Gargoyle) {
            return std::string(kGargoyleForms.at(below(kGargoyleForms.size())));
        }
        return takesName(thing) ? word(PlacementLineBounds::kLongestName) : "";
    }

    u8 upTo(u8 greatest) { return static_cast<u8>(1 + below(greatest)); }

    s32 coordinate() { return static_cast<s32>(below(2 * usize{kFarthest} + 1)) - kFarthest; }

    std::string word(usize longest) {
        std::string word(1 + below(longest), ' ');
        std::ranges::generate(word,
                              [this] { return kNameCharacters.at(below(kNameCharacters.size())); });
        return word;
    }

    Mt19937 m_random{kSeed};
};

} // namespace

TEST_CASE("each thing is placed by a line of its own, with and without a map", "[addons][play]") {
    const std::vector<WrittenLine> lines{
        {.line = {.thing = PlacementThing::Enemy, .name = "GRU", .tier = 1, .count = 6},
         .text = "spawn enemy GRU 1 6 at 0 0 0 0 by 0 0 0"},
        {.line =
             {.thing = PlacementThing::Enemy, .name = "GRU", .tier = 3, .count = 20, .map = "G1"},
         .text = "spawn enemy GRU 3 20 G1 at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::Golem},
         .text = "spawn critter golem at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::Golem, .map = "G1"},
         .text = "spawn critter golem G1 at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::General},
         .text = "spawn critter general at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::General, .map = "G1"},
         .text = "spawn critter general G1 at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::Gargoyle, .name = "LION"},
         .text = "spawn critter gargoyle LION at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::Gargoyle, .name = "LION", .map = "G1"},
         .text = "spawn critter gargoyle LION G1 at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::Generator, .name = "GRU", .tier = 2},
         .text = "spawn generator GRU 2 at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::Generator, .name = "SPECIAL", .map = "G1"},
         .text = "spawn generator SPECIAL 1 G1 at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::Item, .name = "BRASS_LANTERN"},
         .text = "spawn item BRASS_LANTERN at 0 0 0 0 by 0 0 0"},
        {.line = {.thing = PlacementThing::Object, .name = "PAPER_BOAT", .map = "G1"},
         .text = "spawn object PAPER_BOAT G1 at 0 0 0 0 by 0 0 0"},
    };
    for (const auto& [line, text] : lines) {
        CHECK(textOf(line) == text);
        requireSameAfterReading(line);
    }
}

TEST_CASE("the numbers of a line are written whole, in the order of the tail", "[addons][play]") {
    CHECK(textOf(PlacementLine{.name = "GRU",
                               .tier = 1,
                               .count = 6,
                               .point = {125'000, 0, -400'000},
                               .yaw = 900'000,
                               .origin = {.addon = 0, .source = 3, .serial = 7}}) ==
          "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 0 3 7");
    CHECK(textOf(PlacementLine{.thing = PlacementThing::Golem,
                               .point = {-1, 1, -10},
                               .yaw = 1,
                               .origin = {.addon = 7, .source = 256, .serial = 65'535}}) ==
          "spawn critter golem at -1 1 -10 1 by 7 256 65535");
}

TEST_CASE("a line at each bound of its body is the same after it was read", "[addons][play]") {
    for (const PlacementLine& line : bodiesAtTheBounds()) {
        requireSameAfterReading(line);
    }
}

TEST_CASE("a line at each bound of its numbers is the same after it was read", "[addons][play]") {
    for (const s32 x : kCoordinates) {
        for (const s32 y : kCoordinates) {
            for (const s32 z : kCoordinates) {
                for (const s32 yaw : kYaws) {
                    for (const u8 addon : kAddons) {
                        for (const u16 source : kSources) {
                            for (const u16 serial : kSerials) {
                                requireSameAfterReading(PlacementLine{
                                    .thing = PlacementThing::Golem,
                                    .point = {x, y, z},
                                    .yaw = yaw,
                                    .origin = {.addon = addon, .source = source, .serial = serial},
                                });
                            }
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("each of ten thousand seeded lines is the same after it was read", "[addons][play]") {
    SeededLineFactory lines;
    for (u32 number = 0; number < kSeededLines; ++number) {
        CAPTURE(number);
        requireSameAfterReading(lines.create());
    }
}

TEST_CASE("the longest lines are shorter than what the lane takes", "[addons][play]") {
    const auto longestOf = [](PlacementThing thing) {
        return PlacementLine{
            .thing = thing,
            .name = std::string(PlacementLineBounds::kLongestName, 'N'),
            .tier = 1,
            .count = thing == PlacementThing::Enemy ? u8{20} : u8{1},
            .map = std::string(PlacementLineBounds::kLongestMap, 'M'),
            .point = {-kFarthest, -kFarthest, -kFarthest},
            .yaw = kGreatestYaw,
            .origin = {.addon = 7, .source = 256, .serial = 65'535},
        };
    };
    CHECK(textOf(longestOf(PlacementThing::Object)).value_or("").size() == 121);
    CHECK(textOf(longestOf(PlacementThing::Enemy)).value_or("").size() == 125);
    CHECK(textOf(longestOf(PlacementThing::Generator)).value_or("").size() == 126);
    for (const PlacementThing thing :
         {PlacementThing::Object, PlacementThing::Enemy, PlacementThing::Generator}) {
        requireSameAfterReading(longestOf(thing));
    }
}

TEST_CASE("a value one beyond its bound gives no line", "[addons][play]") {
    const std::vector<AlteredLine> lines{
        {.name = "no name",
         .line = altered(PlacementThing::Enemy, [](PlacementLine& line) { line.name = ""; })},
        {.name = "a name of 33 characters",
         .line = altered(PlacementThing::Enemy,
                         [](PlacementLine& line) { line.name = std::string(33, 'N'); })},
        {.name = "a map of 17 characters",
         .line = altered(PlacementThing::Enemy,
                         [](PlacementLine& line) { line.map = std::string(17, 'M'); })},
        {.name = "tier 0",
         .line = altered(PlacementThing::Generator, [](PlacementLine& line) { line.tier = 0; })},
        {.name = "tier 4",
         .line = altered(PlacementThing::Generator, [](PlacementLine& line) { line.tier = 4; })},
        {.name = "count 0",
         .line = altered(PlacementThing::Enemy, [](PlacementLine& line) { line.count = 0; })},
        {.name = "count 21",
         .line = altered(PlacementThing::Enemy, [](PlacementLine& line) { line.count = 21; })},
        {.name = "yaw below",
         .line = altered(PlacementThing::Enemy, [](PlacementLine& line) { line.yaw = -1; })},
        {.name = "yaw above",
         .line = altered(PlacementThing::Enemy,
                         [](PlacementLine& line) { line.yaw = kGreatestYaw + 1; })},
        {.name = "add-on",
         .line =
             altered(PlacementThing::Enemy, [](PlacementLine& line) { line.origin.addon = 8; })},
        {.name = "source",
         .line =
             altered(PlacementThing::Enemy, [](PlacementLine& line) { line.origin.source = 257; })},
    };
    for (const auto& [name, line] : lines) {
        CAPTURE(name);
        CHECK_FALSE(textOf(line).has_value());
    }
    for (usize axis = 0; axis < 3; ++axis) {
        for (const s32 coordinate :
             {kFarthest + 1, -kFarthest - 1, std::numeric_limits<s32>::min()}) {
            CAPTURE(axis, coordinate);
            CHECK_FALSE(textOf(altered(PlacementThing::Enemy, [=](PlacementLine& line) {
                            line.point.at(axis) = coordinate;
                        })).has_value());
        }
    }
}

TEST_CASE("only capitals, digits and the low line stand in a name and in a map", "[addons][play]") {
    constexpr std::string_view kWord = "TIN_CUP";
    for (const usize place : {usize{0}, usize{3}, kWord.size() - 1}) {
        for (u32 value = 0; value <= std::numeric_limits<u8>::max(); ++value) {
            CAPTURE(place, value);
            const auto character = static_cast<char>(value);
            std::string word(kWord);
            word.at(place) = character;
            const bool isSound = kNameCharacters.contains(character);
            CHECK(textOf(PlacementLine{.thing = PlacementThing::Item, .name = word}).has_value() ==
                  isSound);
            CHECK(textOf(PlacementLine{.thing = PlacementThing::Golem, .map = word}).has_value() ==
                  isSound);
        }
    }
}

TEST_CASE("a gargoyle takes one of its three forms and no other", "[addons][play]") {
    const auto gargoyleOf = [](std::string_view form) {
        return PlacementLine{.thing = PlacementThing::Gargoyle, .name = std::string(form)};
    };
    for (const std::string_view form : kGargoyleForms) {
        requireSameAfterReading(gargoyleOf(form));
    }
    for (const std::string_view form :
         {"", "EAG", "EAGLE", "eagl", "GRU", "GAR_EAGL", "GARGOYLE_EAGL"}) {
        CAPTURE(form);
        CHECK_FALSE(textOf(gargoyleOf(form)).has_value());
    }
}

TEST_CASE("a value that a thing does not take gives no line", "[addons][play]") {
    for (const PlacementThing thing : kThings) {
        CAPTURE(static_cast<u32>(thing));
        CHECK(textOf(lineOf(thing)).has_value());
        const PlacementLine named = altered(thing, [](PlacementLine& line) { line.name = "EAGL"; });
        const PlacementLine unnamed = altered(thing, [](PlacementLine& line) { line.name = ""; });
        const PlacementLine tiered = altered(thing, [](PlacementLine& line) { line.tier = 2; });
        const PlacementLine counted = altered(thing, [](PlacementLine& line) { line.count = 2; });
        const PlacementLine mapped = altered(thing, [](PlacementLine& line) { line.map = "G1"; });
        const PlacementLine unmapped = altered(thing, [](PlacementLine& line) { line.map = ""; });
        CHECK(textOf(named).has_value() == takesName(thing));
        CHECK(textOf(unnamed).has_value() != takesName(thing));
        CHECK(textOf(tiered).has_value() == takesTier(thing));
        CHECK(textOf(counted).has_value() == takesCount(thing));
        CHECK(textOf(mapped).has_value() == (thing != PlacementThing::Item));
        CHECK(textOf(unmapped).has_value() == (thing != PlacementThing::Object));
    }
}
