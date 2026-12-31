#include "game/scenes/play/PlayArrivalMediator.h"

#include <algorithm>
#include <memory>
#include <span>
#include <utility>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"

#include "game/addons/play/ActingStageRuleChain.h"
#include "game/addons/play/AddonPlayMediator.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PaletteLineBuilder.h"
#include "game/addons/play/PaletteWarmCommand.h"
#include "game/addons/play/PlacementLineTextBuilder.h"
#include "game/addons/play/PlayFinding.h"
#include "game/addons/play/StagePaletteBuilder.h"
#include "game/level/LevelWorld.h"
#include "game/party/PlayerRuntime.h"
#include "game/scenes/PaletteWarmAdapter.h"
#include "game/scenes/play/PlayTickContext.h"

namespace gdl::game {

namespace {

std::optional<AddonCode> codeOf(PlacementWord word) {
    switch (word) {
    case PlacementWord::Travel: return AddonCode::RefusedTravel;
    case PlacementWord::Pool: return AddonCode::RefusedPool;
    case PlacementWord::Limit: return AddonCode::RefusedLimit;
    case PlacementWord::Placed:
    case PlacementWord::Lane:
    case PlacementWord::Stage:
    case PlacementWord::Form:
    case PlacementWord::Bounds:
    case PlacementWord::Name: break;
    }
    return std::nullopt;
}

} // namespace

PlayArrivalMediator::PlayArrivalMediator(const PlayLevelContext& level, PlayPartyFacade& party,
                                         PlayCombatFacade& combat, PlayConsoleFacade& console,
                                         PlayCameraFacade& cameras,
                                         PlayEncounterMediator& encounter, PlayTravelFacade& travel)
    : m_level(level), m_party(party), m_combat(combat), m_console(console),
      m_stage(level, party, combat, console, cameras, encounter, travel,
              PlayOutputFacade::ConsolePlay::Offline) {}

void PlayArrivalMediator::open(AddonPlayMediator* addons) {
    close();
    m_addons = addons;
    if (m_addons == nullptr) {
        return;
    }
    const LevelWorld& world = *m_level.world();
    m_actingStage = ActingStageRuleChain::keyOf({.isTower = world.isTower(),
                                                 .isImportedWorld = world.imported() != nullptr,
                                                 .realm = world.ref().realmId,
                                                 .level = world.ref().name});
    if (!m_actingStage) {
        return;
    }
    StageSchedule stage = loadedSchedule();
    if (stage.arrivals.empty()) {
        return;
    }
    const u32 tickRate = m_level.simulationTickRate();
    ArrivalScheduleIterator turns(stage.entries(), tickRate);
    m_schedule.emplace(RunningSchedule{
        .stage = std::move(stage), .turns = std::move(turns), .clock = PlayTicksAdapter(tickRate)});
}

void PlayArrivalMediator::noteStageOpened() const {
    if (m_addons != nullptr) {
        m_addons->noteStageOpened(m_actingStage.has_value());
    }
}

void PlayArrivalMediator::close() {
    m_schedule.reset();
    m_actingStage.reset();
    m_addons = nullptr;
}

std::optional<ConsoleAction> PlayArrivalMediator::offerLine() {
    if (!m_schedule) {
        return std::nullopt;
    }
    m_schedule->clock.takeReading(m_combat.playSeconds());
    const usize occupiedSeats = m_party.joinedCount();
    if (occupiedSeats == 0 || !m_schedule->lane.hasShareLeft()) {
        return std::nullopt;
    }
    const std::optional<PlacementOrigin> turn =
        m_schedule->turns.offer({.playTicks = m_schedule->clock.ticks(),
                                 .occupiedSeats = occupiedSeats,
                                 .isPartyLeaving = m_stage.isPartyLeaving(),
                                 .isBossFallen = m_combat.bossSequence().fallen()});
    return turn ? lineOf(*turn) : std::nullopt;
}

void PlayArrivalMediator::settleStep(std::vector<PlacementReport>& reports, f64 deltaSeconds) {
    if (!m_schedule) {
        return;
    }
    if (const auto turn = std::exchange(m_schedule->issued, std::nullopt)) {
        PlacementReport report{.word = PlacementWord::Form, .origin = turn->origin};
        if (!reports.empty() && reports.back().origin == turn->origin) {
            report = reports.back();
            reports.pop_back();
        }
        settle(*turn, report);
    }
    m_schedule->lane.noteTicks(
        static_cast<u32>(PlayTickContext::ticksOf(deltaSeconds, m_level.simulationTickRate())));
}

StageSchedule PlayArrivalMediator::loadedSchedule() {
    const std::shared_ptr<const AddonPlaySet> set = m_addons->setInPlay();
    if (set == nullptr) {
        return {};
    }
    StageSchedule stage = StageScheduleBuilder::build(*set, *m_actingStage);
    const std::vector<StagePaletteRow> needed = StagePaletteBuilder::build(stage);
    if (needed.empty()) {
        return stage;
    }
    PaletteWarmAdapter things(m_stage, m_console, m_combat.opponentFacade());
    const WarmedPalette warmed = PaletteWarmCommand(*set, *m_actingStage, things).execute(needed);
    things.logWarmed();
    for (const PlayFinding& finding : warmed.findings) {
        m_addons->report(finding);
    }
    stage.leaveOut(warmed.dropped);
    return stage;
}

std::optional<ConsoleAction> PlayArrivalMediator::lineOf(const PlacementOrigin& turn) {
    const StageArrival& arrival = *m_schedule->stage.arrivalOf(turn);
    const PackageManifest& manifest = arrival.addon->package->manifest;
    const std::optional<PlacementLine> line = PaletteLineBuilder::build(
        manifest.palette.at(arrival.entry.paletteEntry), manifest, arrival.entry, turn);
    std::optional<std::string> text = line ? PlacementLineTextBuilder::build(*line) : std::nullopt;
    const IssuedTurn issued{.origin = turn, .asked = line ? line->count : arrival.entry.count};
    m_schedule->turns.issue(turn);
    if (!text) {
        settle(issued, {.word = PlacementWord::Bounds, .origin = turn});
        return std::nullopt;
    }
    if (const auto refusal = LanePacingStrategy::refusal(m_console.consoleSpawns(), issued.asked)) {
        settle(issued, {.word = *refusal, .origin = turn});
        return std::nullopt;
    }
    m_schedule->lane.noteLine();
    m_schedule->issued = issued;
    return ConsoleAction{.seat = lowestSeat(), .line = *std::move(text)};
}

void PlayArrivalMediator::settle(const IssuedTurn& turn, const PlacementReport& report) {
    m_schedule->turns.settle(turn.origin, report.word, m_schedule->clock.ticks());
    tell(turn, report);
}

void PlayArrivalMediator::tell(const IssuedTurn& turn, const PlacementReport& report) const {
    const StageArrival& arrival = *m_schedule->stage.arrivalOf(turn.origin);
    std::string entry(arrival.entry.id.text());
    if (const std::optional<AddonCode> code = codeOf(report.word)) {
        m_addons->report({.addon = arrival.addon->id,
                          .code = *code,
                          .subject = std::move(entry),
                          .level = *m_actingStage});
        return;
    }
    m_addons->notePlacement({.addon = arrival.addon->id,
                             .entry = std::move(entry),
                             .level = *m_actingStage,
                             .word = report.word,
                             .placed = report.count,
                             .asked = turn.asked});
}

u8 PlayArrivalMediator::lowestSeat() const {
    s32 lowest = PlayLevelContext::kPlayerCount - 1;
    for (const PlayerRuntime& player : m_party.members()) {
        if (!player.departed) {
            lowest = std::min(lowest, player.actor.player());
        }
    }
    return static_cast<u8>(lowest);
}

} // namespace gdl::game
