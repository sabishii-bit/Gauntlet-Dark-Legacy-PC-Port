#include "game/scenes/PlacementLineAdapter.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/lane/LaneTail.h"
#include "engine/addons/lane/LaneTailBuilder.h"
#include "engine/core/Types.h"

#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementLineTextBuilder.h"
#include "game/addons/play/PlacementPoseAdapter.h"
#include "game/console/SpawnRequest.h"
#include "game/critters/CombatantKind.h"
#include "game/rollback/ConsoleAction.h"
#include "game/rollback/SharedConsoleWords.h"

namespace gdl::game {
namespace {

static_assert(kLongestLine == ConsoleAction::kMaxLine);
static_assert(PlacementLineBounds::kGreatestTier == SpawnRequest::kMostTier);
static_assert(PlacementLineBounds::kGreatestCount == SpawnRequest::kMostSpawned);
static_assert(PlacementLineBounds::kGargoyleForms == SpawnRequest::kGargoyleForms);

std::optional<PlacementThing> greatOneOf(CombatantKind kind) {
    switch (kind) {
    case CombatantKind::Golem: return PlacementThing::Golem;
    case CombatantKind::General: return PlacementThing::General;
    case CombatantKind::Gargoyle: return PlacementThing::Gargoyle;
    case CombatantKind::Unknown:
    case CombatantKind::Boss: break;
    }
    return std::nullopt;
}

std::optional<PlacementThing> thingOf(const SpawnRequest& request) {
    switch (request.kind) {
    case SpawnRequest::Kind::Enemy: return PlacementThing::Enemy;
    case SpawnRequest::Kind::Critter: return greatOneOf(request.critter);
    case SpawnRequest::Kind::Generator: return PlacementThing::Generator;
    case SpawnRequest::Kind::Item: return PlacementThing::Item;
    case SpawnRequest::Kind::Object: return PlacementThing::Object;
    case SpawnRequest::Kind::Thing: break;
    }
    return std::nullopt;
}

std::string nameOf(const SpawnRequest& request) {
    if (request.kind != SpawnRequest::Kind::Critter) {
        return request.name;
    }
    return request.form.empty() ? std::string{}
                                : request.form.substr(SpawnRequest::kGargoylePrefix.size());
}

PlacementOrigin originOf(const LaneTail& tail) {
    return {.addon = tail.addon, .source = tail.source, .serial = tail.serial};
}

std::optional<std::string> writtenAgain(const SpawnRequest& request, const LaneTail& tail) {
    const auto thing = thingOf(request);
    if (!thing) {
        return std::nullopt;
    }
    return PlacementLineTextBuilder::build({.thing = *thing,
                                            .name = nameOf(request),
                                            .tier = static_cast<u8>(request.tier),
                                            .count = static_cast<u8>(request.count),
                                            .map = request.map.value_or(std::string{}),
                                            .point = tail.point,
                                            .yaw = tail.yaw,
                                            .origin = originOf(tail)});
}

bool isNumber(std::string_view word) {
    return std::ranges::all_of(word,
                               [](char character) { return character >= '0' && character <= '9'; });
}

std::optional<SpawnRequest> canonicalThing(std::string_view line, const LaneTail& tail) {
    const std::vector<std::string> words = splitConsoleWords(line.substr(0, tail.bodyLength));
    auto request = parseSpawn(std::span<const std::string>{words}.subspan(1));
    if (!request || writtenAgain(*request, tail) != line ||
        (request->map && isNumber(*request->map))) {
        return std::nullopt;
    }
    return *std::move(request);
}

} // namespace

std::optional<PlacementLineAdapter::Reading>
PlacementLineAdapter::read(const ConsoleAction& action) {
    const std::string_view line{action.line};
    const std::vector<u8> bytes{line.begin(), line.end()};
    const LaneTailReading reading = LaneTailBuilder::read(bytes);
    if (reading.fault != LaneTailFault::None) {
        return std::nullopt;
    }
    return Reading{.origin = originOf(reading.tail),
                   .pose = PlacementPoseAdapter::fromNumbers(reading.tail.point, reading.tail.yaw),
                   .thing = canonicalThing(line, reading.tail)};
}

} // namespace gdl::game
