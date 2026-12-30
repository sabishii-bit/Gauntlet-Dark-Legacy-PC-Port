#include "game/addons/play/PlacementLineTextBuilder.h"

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <string_view>

#include "engine/addons/lane/LaneTail.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/core/Types.h"

namespace gdl::game {

namespace {

constexpr usize kLongestForm =
    std::ranges::max(PlacementLineBounds::kGargoyleForms, {}, &std::string_view::size).size();

struct ThingForm {
    PlacementThing thing = PlacementThing::Enemy;
    std::string_view words;
    usize longestName = 0;
    bool hasTier = false;
    bool hasCount = false;
    LenderRule map = LenderRule::Optional;
};

constexpr std::array kThingForms{
    ThingForm{.thing = PlacementThing::Enemy,
              .words = "spawn enemy",
              .longestName = PlacementLineBounds::kLongestName,
              .hasTier = true,
              .hasCount = true},
    ThingForm{.thing = PlacementThing::Golem, .words = "spawn critter golem"},
    ThingForm{.thing = PlacementThing::General, .words = "spawn critter general"},
    ThingForm{.thing = PlacementThing::Gargoyle,
              .words = "spawn critter gargoyle",
              .longestName = kLongestForm},
    ThingForm{.thing = PlacementThing::Generator,
              .words = "spawn generator",
              .longestName = PlacementLineBounds::kLongestName,
              .hasTier = true},
    ThingForm{.thing = PlacementThing::Item,
              .words = "spawn item",
              .longestName = PlacementLineBounds::kLongestName,
              .map = LenderRule::Refused},
    ThingForm{.thing = PlacementThing::Object,
              .words = "spawn object",
              .longestName = PlacementLineBounds::kLongestName,
              .map = LenderRule::Required},
};

constexpr const ThingForm& formOf(PlacementThing thing) {
    return kThingForms.at(static_cast<usize>(thing));
}

static_assert(std::ranges::all_of(kThingForms, [](const ThingForm& form) {
    return &formOf(form.thing) == &form;
}));

constexpr usize lengthOf(u32 number) {
    usize length = 1;
    for (u32 rest = number / 10; rest > 0; rest /= 10) {
        ++length;
    }
    return length;
}

constexpr usize longestBodyOf(const ThingForm& form) {
    return form.words.size() + (form.longestName > 0 ? 1 + form.longestName : 0) +
           (form.hasTier ? 1 + lengthOf(PlacementLineBounds::kGreatestTier) : 0) +
           (form.hasCount ? 1 + lengthOf(PlacementLineBounds::kGreatestCount) : 0) +
           (form.map == LenderRule::Refused ? 0 : 1 + PlacementLineBounds::kLongestMap);
}

constexpr usize longestBody() {
    usize longest = 0;
    for (const ThingForm& form : kThingForms) {
        longest = std::max(longest, longestBodyOf(form));
    }
    return longest;
}

constexpr usize kPointAxes = std::tuple_size_v<decltype(PlacementLine::point)>;
constexpr usize kLongestTail =
    std::string_view(" at").size() +
    kPointAxes * (std::string_view(" -").size() + lengthOf(LaneTailBounds::kGreatestCoordinate)) +
    1 + lengthOf(LaneTailBounds::kGreatestYaw) + std::string_view(" by").size() + 1 +
    lengthOf(LaneTailBounds::kGreatestAddon) + 1 + lengthOf(LaneTailBounds::kGreatestSource) + 1 +
    lengthOf(LaneTailBounds::kGreatestSerial);
constexpr usize kLongestObjectLine = longestBodyOf(formOf(PlacementThing::Object)) + kLongestTail;
constexpr usize kLongestOfEveryLine = longestBody() + kLongestTail;

static_assert(kLongestObjectLine == 121);
static_assert(kLongestOfEveryLine == 126);
static_assert(kLongestObjectLine <= kLongestLine && kLongestOfEveryLine <= kLongestLine);
static_assert(LaneTailBounds::kGreatestSerial == std::numeric_limits<u16>::max());

bool isSpelledSoundly(std::string_view word) {
    return std::ranges::all_of(word, [](char character) {
        return (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9') ||
               character == '_';
    });
}

bool isNameSound(const PlacementLine& line, const ThingForm& form) {
    if (line.thing == PlacementThing::Gargoyle) {
        return std::ranges::contains(PlacementLineBounds::kGargoyleForms, line.name);
    }
    return line.name.empty() == (form.longestName == 0) && line.name.size() <= form.longestName &&
           isSpelledSoundly(line.name);
}

bool isMapSound(const PlacementLine& line, const ThingForm& form) {
    const bool mayStand =
        line.map.empty() ? form.map != LenderRule::Required : form.map != LenderRule::Refused;
    return mayStand && line.map.size() <= PlacementLineBounds::kLongestMap &&
           isSpelledSoundly(line.map);
}

bool isNumberSound(u8 number, bool isTaken, u8 greatest) {
    return number >= 1 && number <= (isTaken ? greatest : 1);
}

bool isBodySound(const PlacementLine& line, const ThingForm& form) {
    return isNameSound(line, form) && isMapSound(line, form) &&
           isNumberSound(line.tier, form.hasTier, PlacementLineBounds::kGreatestTier) &&
           isNumberSound(line.count, form.hasCount, PlacementLineBounds::kGreatestCount);
}

bool isTailSound(const PlacementLine& line) {
    constexpr s32 kFarthest = LaneTailBounds::kGreatestCoordinate;
    constexpr s32 kGreatestYaw = LaneTailBounds::kGreatestYaw;
    return std::ranges::all_of(line.point,
                               [](s32 coordinate) {
                                   return coordinate >= -kFarthest && coordinate <= kFarthest;
                               }) &&
           line.yaw >= 0 && line.yaw <= kGreatestYaw &&
           line.origin.addon <= LaneTailBounds::kGreatestAddon &&
           line.origin.source <= LaneTailBounds::kGreatestSource;
}

} // namespace

std::optional<std::string> PlacementLineTextBuilder::build(const PlacementLine& line) {
    const ThingForm& form = formOf(line.thing);
    if (!isBodySound(line, form) || !isTailSound(line)) {
        return std::nullopt;
    }
    std::string text(form.words);
    if (form.longestName > 0) {
        text += std::format(" {}", line.name);
    }
    if (form.hasTier) {
        text += std::format(" {}", line.tier);
    }
    if (form.hasCount) {
        text += std::format(" {}", line.count);
    }
    if (!line.map.empty()) {
        text += std::format(" {}", line.map);
    }
    text += std::format(" at {} {} {} {} by {} {} {}", line.point.at(0), line.point.at(1),
                        line.point.at(2), line.yaw, line.origin.addon, line.origin.source,
                        line.origin.serial);
    return text;
}

} // namespace gdl::game
