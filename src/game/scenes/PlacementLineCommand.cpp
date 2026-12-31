#include "game/scenes/PlacementLineCommand.h"

#include <optional>

#include "engine/core/Types.h"

#include "game/addons/play/ArrivalLimits.h"
#include "game/addons/play/PlacementPoseAdapter.h"
#include "game/addons/play/PlacementReport.h"
#include "game/console/SpawnRequest.h"
#include "game/level/LevelCatalog.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PlacementLineAdapter.h"
#include "game/scenes/PlacementStance.h"
#include "game/scenes/SharedConsoleVerbs.h"

namespace gdl::game {
namespace {

using Kind = SpawnRequest::Kind;

static_assert(ArrivalLimits::kMostPlacementsOfAStage == ConsoleStageFacade::kMaximumConsoleSpawns);

PlacementStance stanceOf(const PlacementPose& pose, Kind kind) {
    const f32 turnedAsAnItem = -pose.yaw;
    return {.anchor = pose.position,
            .step = -pose.facing,
            .lead = 0.0f,
            .facing = pose.facing,
            .yaw = kind == Kind::Generator ? turnedAsAnItem : pose.yaw};
}

} // namespace

PlacementReport PlacementLineCommand::execute(const PlacementLineAdapter::Reading& line) {
    const Answer answer = answerTo(line);
    return {.word = answer.word, .count = static_cast<u8>(answer.placed), .origin = line.origin};
}

PlacementLineCommand::Answer
PlacementLineCommand::answerTo(const PlacementLineAdapter::Reading& line) {
    if (!line.thing) {
        return {.word = PlacementWord::Form};
    }
    if (!m_stage.isOpen()) {
        return {.word = PlacementWord::Stage};
    }
    if (m_stage.isPartyLeaving()) {
        return {.word = PlacementWord::Travel};
    }
    if (!consolePointInRange(line.pose.position)) {
        return {.word = PlacementWord::Bounds};
    }
    const SpawnRequest& thing = *line.thing;
    if (static_cast<u32>(thing.count) > m_stage.spawnsLeft()) {
        return {.word = PlacementWord::Limit};
    }
    std::optional<LevelRef> lender;
    if (thing.map) {
        lender = m_stage.levelNamed(*thing.map);
        if (!lender) {
            return {.word = PlacementWord::Name};
        }
    }
    return place(thing, lender, stanceOf(line.pose, thing.kind));
}

PlacementLineCommand::Answer PlacementLineCommand::place(const SpawnRequest& thing,
                                                         const std::optional<LevelRef>& lender,
                                                         const PlacementStance& stance) {
    if (!hasFloor(stance, thing.count) || !hasRoom(thing)) {
        return {.word = PlacementWord::Pool};
    }
    const bool isGreatOne = thing.kind == Kind::Critter;
    if (isGreatOne && !m_placing.warmGreatOne(thing, lender)) {
        return {.word = PlacementWord::Name};
    }
    const s32 most = thing.kind == Kind::Enemy ? m_stage.freeSlots() : thing.count;
    if (const s32 placed = m_placing.place(thing, lender, stance, most).placed; placed > 0) {
        return {.word = PlacementWord::Placed, .placed = placed};
    }
    return {.word = isGreatOne ? PlacementWord::Pool : PlacementWord::Name};
}

bool PlacementLineCommand::hasFloor(const PlacementStance& stance, s32 count) const {
    for (s32 index = 0; index < count; ++index) {
        if (m_placing.floorUnder(stance.spot(index))) {
            return true;
        }
    }
    return false;
}

bool PlacementLineCommand::hasRoom(const SpawnRequest& thing) const {
    switch (thing.kind) {
    case Kind::Enemy: return m_stage.freeSlots() > 0;
    case Kind::Object: return m_stage.hasObjectRoom();
    case Kind::Critter:
    case Kind::Generator:
    case Kind::Item:
    case Kind::Thing: break;
    }
    return true;
}

} // namespace gdl::game
