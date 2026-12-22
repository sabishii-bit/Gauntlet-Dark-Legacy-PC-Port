#include <algorithm>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/level/BossKinds.h"
#include "game/netplay/OnlineParty.h"
#include "game/online/NativeOnlinePlayData.h"
#include "game/online/TravelOpening.h"
#include "game/scenes/ClassUnlocks.h"
#include "game/scenes/ConsoleTravel.h"
#include "game/tower/LevelBeaten.h"

namespace gdl::game {
namespace {
bool sameShop(const ShopSetup& a, const ShopSetup& b) {
    return a.source == b.source && a.destination == b.destination && a.expanded == b.expanded &&
           a.fallen == b.fallen && a.maxima == b.maxima && a.totals == b.totals &&
           a.ending == b.ending;
}
}

const MatchParty* NativeOnlinePlay::Data::Boundary::selectOwners(const MatchOwners& owners) {
    if (profiles) {
        return &*profiles;
    }
    for (usize seat = 0; seat < owners.size(); ++seat) {
        if (owners[seat] != 0) {
            continue;
        }
        std::erase_if(members, [seat](const PartyMember& member) {
            return member.player == static_cast<s32>(seat);
        });
        if (shop) {
            shop->totals[seat] = {};
            shop->fallen.erase(seat);
        }
    }
    profiles = profilesOf(members, owners);
    return profiles ? &*profiles : nullptr;
}

bool NativeOnlinePlay::Data::Boundary::admit(
    const MatchContext& next, const MatchParty& received,
    std::array<ConsoleCheats, PlayOptions::kSeats>& cheats) {
    auto continuing = next.owners;
    auto previous = received;
    for (usize seat = 0; seat < next.owners.size(); ++seat) {
        if (next.owners[seat] == 0 || sourceOwners[seat] == next.owners[seat]) {
            continue;
        }
        if (next.transition != MatchTransition::Travel || !received[seat]) {
            return false;
        }
        continuing[seat] = 0;
        previous[seat].reset();
        cheats[seat] = {};
    }
    const auto* canonical = selectOwners(continuing);
    return canonical != nullptr && sameProfiles(*canonical, previous) &&
           TravelOpening::appendArrivals(members, received);
}

bool NativeOnlinePlay::Data::prepareBoundary() {
    if (!boundary || !session->host()) {
        return false;
    }
    auto& next = *boundary;
    constexpr usize kPrepareBudget = (InputCommand::kSeats - 1) * (InputCommand::kSeats + 2);
    static_assert(kPrepareBudget <= MatchSession::kControlBudget);
    next.deferred =
        session->match().queuedControls() + kPrepareBudget > MatchSession::kControlBudget;
    if (next.deferred) {
        return true;
    }
    const auto owners = session->match().activeOwners();
    const auto* profiles = next.selectOwners(owners);
    if (!profiles) {
        return false;
    }
    if (next.transition == MatchTransition::Regroup) {
        for (const auto& player : level->scene.participants()) {
            if (!player.departed && owners[static_cast<usize>(player.actor.player())] == 0) {
                next.verified.clear();
                break;
            }
        }
        return session->prepareRegroup(next.scene, *profiles, next.verified);
    }
    if (next.transition == MatchTransition::Travel) {
        if (session->pendingJoins() == 0) {
            return session->prepareTravel(next.scene, *profiles, next.challengeWon);
        }
        auto travel = options;
        travel.consoleCheats = consoleCheats;
        if (const auto bytes = TravelOpening::encode(next.sourceEpoch + 1, next.scene, next.members,
                                                     travel, setup->stopTimeTotal(), arrival)) {
            return session->prepareTravel(next.scene, *profiles, next.challengeWon, *bytes);
        }
    }
    return session->match().prepare(next.scene, next.transition, profiles,
                                    next.shop ? &*next.shop : nullptr, next.challengeWon);
}

bool NativeOnlinePlay::Data::travel() {
    if (!level || boundary || outcome != NativeRollbackDriver::Status::Travel) {
        fail(Failure::Scene);
        return false;
    }
    const auto& scene = level->scene;
    const auto& world = level->world;
    for (usize seat = 0; seat < consoleCheats.size(); ++seat) {
        consoleCheats[seat] = scene.cheats(static_cast<s32>(seat));
    }
    const auto& consoleTravel = scene.consoleTravelRequest();
    const auto consoleKind =
        consoleTravel ? std::optional{consoleTravelKind(world.ref(), consoleTravel->destination,
                                                        secretParent)}
                      : std::nullopt;
    const bool returning = consoleKind
                               ? *consoleKind == ConsoleTravelKind::ReturnToParent
                               : (scene.secretTravel() && world.ref().isSecret()) ||
                                     (secretParent && ExpansionStages::parksParent(world.ref()));
    if (returning && (!parent || !secretParent)) {
        fail(Failure::Scene);
        return false;
    }
    const auto route =
        returning ? secretParent
                  : ExpansionStages::destination(scene, session->room()->settings.expansions);
    if (!route) {
        fail(Failure::Scene);
        return false;
    }
    const auto& destination = *route;
    const bool entering = consoleKind ? *consoleKind == ConsoleTravelKind::EnterChallenge
                                      : !returning && (scene.secretTravel() ||
                                                       ExpansionStages::parksParent(destination));
    const auto id = NativeOnlinePlay::sceneId(*services.levels, destination);
    if (!id) {
        fail(Failure::Scene);
        return false;
    }
    Boundary next;
    next.sourceOwners = session->match().context().owners;
    next.sourceEpoch = epoch;
    next.consoleTravel = consoleTravel.has_value();
    next.sourceTick = level->driver.confirmedTick();
    next.scene = *id;
    next.members = scene.party();
    const auto* info = world.level();
    std::optional<LevelBeaten> beaten;
    const bool completed = !consoleTravel && !scene.gatewayDeparture() &&
                           world.imported() != nullptr &&
                           ExpansionStages::complete(scene, next.members);
    if (!consoleTravel && world.imported() == nullptr && !world.isTower() &&
        !scene.secretTravel()) {
        const usize recorded =
            recordLevelBeaten(next.members, world.ref().realmId, world.ref().index,
                              info != nullptr ? info->rune : 0, info != nullptr ? info->legend : 0);
        if (recorded > 0 && destination.isTower()) {
            beaten = LevelBeaten{world.ref().realmId, world.ref().index};
        }
    }
    if (entering || returning) {
        next.transition = entering ? MatchTransition::SecretEnter : MatchTransition::SecretReturn;
        next.challengeWon =
            !consoleTravel && returning && world.ref().isSecret() && scene.challenge().won();
    } else if (completed ||
               (!consoleTravel && !world.imported() && !world.isTower() && destination.isTower())) {
        const auto source = NativeOnlinePlay::sceneId(*services.levels, world.ref());
        if (!source) {
            fail(Failure::Scene);
            return false;
        }
        next.transition = MatchTransition::Shop;
        next.scene = *source;
        ShopSetup shopState;
        shopState.source = next.scene;
        shopState.destination = *id;
        shopState.expanded = services.config->game.expandedShop;
        const BossStage* stage = info != nullptr ? bossStageOf(info->bossType) : nullptr;
        shopState.ending =
            stage != nullptr && stage->finale.has_value() && scene.victory().finished();
        shopState.maxima = info != nullptr ? info->shopMaxima : std::array<s32, 3>{1000, 100, 1000};
        for (const auto& result : scene.levelResults()) {
            if (result.player < 0 || result.player >= static_cast<s32>(shopState.totals.size())) {
                fail(Failure::Party);
                return false;
            }
            shopState.totals[static_cast<usize>(result.player)] = result.totals;
        }
        for (const auto& member : next.members) {
            if (member.fallen) {
                shopState.fallen.insert(static_cast<usize>(member.player));
            }
        }
        if (!shopState.valid()) {
            fail(Failure::Scene);
            return false;
        }
        next.shop = shopState;
    }
    boundary = std::move(next);
    if (const auto* pending = session->match().pendingNativeContext();
        pending != nullptr && !boundary->matches(*pending)) {
        fail(Failure::Scene);
        return false;
    }
    if (entering) {
        level->chain.active.drops = session->match().dropsFor(epoch);
    }
    if (!session->match().completeNativeBoundary(boundary->sourceEpoch, boundary->sourceTick)) {
        fail(Failure::Session);
        return false;
    }
    options = {};
    arrival = {};
    if ((ExpansionStages::isTower(destination) || ExpansionStages::parksParent(destination)) &&
        !consoleTravel && !scene.gatewayDeparture()) {
        arrival = ExpansionStages::arrival(scene, level->opening.members);
    }
    options.welcome = false;
    options.arriving = true;
    options.arrivalWorld = static_cast<u32>(std::max(world.ref().realmId, 0));
    options.beaten = beaten;
    if (consoleTravel) {
        options.arriving = false;
        options.position = consoleTravel->position;
        options.yaw = consoleTravel->yaw;
    }
    if (session->host() && !prepareBoundary()) {
        fail(Failure::Session);
        return false;
    }
    endTowerVisit(true);
    towerShop.close(stageScene());
    quiet();
    phase = Phase::Loading;
    return true;
}

bool NativeOnlinePlay::Data::checkpointLocals(const MatchParty& profiles, bool save) {
    if (!selection->checkpoint(*session, profiles)) {
        fail(Failure::Party);
        return false;
    }
    if (save) {
        saveLocals();
    }
    return true;
}

bool NativeOnlinePlay::Data::loadShop() {
    auto& match = session->match();
    const auto* received = match.shop().setup();
    if (received == nullptr) {
        return false;
    }
    if (!boundary || !boundary->shop || !sameShop(*boundary->shop, *received)) {
        fail(Failure::Scene);
        return false;
    }
    const auto source = NativeOnlinePlay::levelOf(*services.levels, received->source);
    const auto destination = NativeOnlinePlay::levelOf(*services.levels, received->destination);
    if (!source || !destination || source->isTower() || source->isSecret() ||
        (!destination->isTower() && !ExpansionStages::sceneId(*destination)) || secretParent) {
        fail(Failure::Scene);
        return false;
    }
    if (completionEpoch != match.context().epoch) {
        if (!level || level->world.ref() != *source ||
            (level->world.level() == nullptr && !level->world.imported())) {
            fail(Failure::Scene);
            return false;
        }
        const auto* imported = level->world.imported();
        const s32 boss =
            imported ? (imported->importedBoss() ? 0 : -1) : level->world.level()->bossType;
        quiet();
        level.reset();
        entry.close();
        completion.open(*device, services, *source, boss, received->ending);
        completionEpoch = match.context().epoch;
    } else {
        completion.update(services);
    }
    if (completion.phase() == OnlineCompletion::Phase::Failed) {
        fail(Failure::Assets);
        return false;
    }
    if (completion.phase() != OnlineCompletion::Phase::Ready) {
        return false;
    }
    std::vector<LevelResults> results;
    for (const auto& member : boundary->members) {
        results.push_back({member.player, received->totals[static_cast<usize>(member.player)]});
    }
    const auto& route = completion.selection();
    if (!shop.open(*device, services, boundary->members, results, received->maxima, source->name,
                   route.visit, route.bossLevel)) {
        fail(Failure::Assets);
        return false;
    }
    shopSetup = *received;
    epoch = match.context().epoch;
    afterShop = true;
    saveAfterShop = true;
    shopFinished = false;
    boundary.reset();
    if (!match.loaded()) {
        fail(Failure::Session);
        return false;
    }
    return true;
}

bool NativeOnlinePlay::Data::load(const SessionInputs::Frame& devices) {
    auto& match = session->match();
    const auto& next = match.context();
    const bool initial = epoch == 0;
    const MatchParty* profiles = initial ? session->party() : match.travelParty();
    if (profiles == nullptr) {
        return false;
    }
    if (next.transition == MatchTransition::Regroup) {
        if (!enterRegroup(*profiles)) {
            fail(Failure::Party);
            return false;
        }
        return true;
    }
    if (initial) {
        const auto canonical = profilesOf(setup->party(), next.owners);
        if (next.transition != (joining ? MatchTransition::Travel : MatchTransition::Start) ||
            next.scene != setup->scene() || !canonical || !sameProfiles(*canonical, *profiles)) {
            fail(Failure::Party);
            return false;
        }
    } else {
        if (!boundary || !boundary->matches(next) ||
            (entryEpoch != next.epoch && !boundary->admit(next, *profiles, consoleCheats))) {
            fail(Failure::Party);
            return false;
        }
    }
    if (next.transition == MatchTransition::Shop) {
        return loadShop();
    }
    const auto destination = NativeOnlinePlay::levelOf(*services.levels, next.scene);
    if (!destination || next.transition == MatchTransition::Resume) {
        fail(Failure::Scene);
        return false;
    }
    const bool entering = next.transition == MatchTransition::SecretEnter;
    const bool returning = next.transition == MatchTransition::SecretReturn;
    const auto members = joining   ? std::span<const PartyMember>(joining->members)
                         : initial ? setup->party()
                                   : std::span<const PartyMember>(boundary->members);
    if (entryEpoch != next.epoch) {
        for (usize seat = 0; seat < next.owners.size(); ++seat) {
            if (next.owners[seat] == 0) {
                consoleCheats[seat] = {};
            }
        }
        if (entering) {
            if ((!destination->isSecret() && !ExpansionStages::parksParent(*destination)) ||
                !current || current->isSecret() || secretParent || parent || !level) {
                fail(Failure::Scene);
                return false;
            }
            secretParent = current;
            level->shelve();
            level->unbind();
            level->scene.suspendForChallenge();
            parent = std::move(level);
        } else if (returning) {
            if (!current || (!current->isSecret() && !ExpansionStages::parksParent(*current)) ||
                !secretParent || *secretParent != *destination || !parent) {
                fail(Failure::Scene);
                return false;
            }
            if (!checkpointLocals(*profiles, false)) {
                return false;
            }
            const s32 character = SecretChallenge::classFor(current->index);
            if (next.challengeWon && character >= 8 && character < kClassCount) {
                const auto reward = static_cast<u16>(1U << static_cast<u32>(character - 8));
                for (auto& member : selection->localMembers()) {
                    member.save.classUnlock |= reward;
                }
                if (unlocks != nullptr) {
                    unlocks->unlockClasses(reward);
                }
            }
            if (!boundary->consoleTravel) {
                saveLocals();
            }
        } else if (boundary && boundary->consoleTravel) {
            if (!destination->isSecret()) {
                parent.reset();
                secretParent.reset();
            }
        } else if (destination->isSecret() || secretParent) {
            fail(Failure::Scene);
            return false;
        }
        if (afterShop) {
            if (!checkpointLocals(*profiles, saveAfterShop)) {
                return false;
            }
            afterShop = saveAfterShop = false;
            shop.close();
            shopSetup.reset();
        }
        level.reset();
        completion.close();
        entry.open(*device, services, *destination, members, returning);
        entryEpoch = next.epoch;
    } else {
        const auto local = selection->inputs(*session, devices);
        if (!local) {
            fail(Failure::Input);
            return false;
        }
        if (entry.phase() == OnlineLevelEntry::Phase::Movie) {
            for (usize index = 0; index < session->seats().size(); ++index) {
                if ((*local)[index].movieSkipPressed &&
                    !match.requestMovieSkip(session->seats()[index])) {
                    fail(Failure::Input);
                    return false;
                }
            }
        }
        entry.update(*device, services, match.movieSkipReady());
    }
    if (entry.phase() == OnlineLevelEntry::Phase::Failed) {
        fail(Failure::Assets);
        return false;
    }
    if (entry.phase() != OnlineLevelEntry::Phase::Ready) {
        return false;
    }
    if (returning) {
        for (auto& member : boundary->members) {
            const auto seat = static_cast<usize>(member.player);
            if (seat >= profiles->size() || !(*profiles)[seat]) {
                fail(Failure::Party);
                return false;
            }
            member.save = (*profiles)[seat]->gameplayCopy();
        }
        level = std::move(parent);
        level->resumed = SecretReturnCommand{
            .members = {members.begin(), members.end()},
            .cheats = consoleCheats,
            .stopTimeTotal = setup->stopTimeTotal(),
            .relocation = boundary && boundary->consoleTravel ? options.position : std::nullopt,
            .challengeWon = next.challengeWon};
        level->resumed->execute(level->scene, setup->stopTimeTotal());
        if (!level->bind(match) || !applyDrops(*level)) {
            fail(Failure::Scene);
            return false;
        }
    } else {
        auto candidate = std::make_unique<Level>();
        candidate->opening = StageOpeningBuilder::Opening::capture(
            *destination, members, options, consoleCheats, setup->stopTimeTotal());
        candidate->opening.arrival = arrival;
        if (!stages.build(candidate->opening, StageOpeningBuilder::Seating::of(session->seats()),
                          candidate->world, candidate->scene)) {
            log::error("Native online stage {} could not open", destination->name);
            fail(Failure::Assets);
            return false;
        }
        if (!candidate->scene.nativePresentationReady()) {
            log::error("Native online stage {} is missing presentation assets", destination->name);
            fail(Failure::Assets);
            return false;
        }
        if (!candidate->bind(match)) {
            PlayScene::NativeDigestProfile profile;
            const auto digest = candidate->scene.nativeAgreementDigest(&profile);
            const auto missing = std::ranges::find_if(
                profile.samples, [](const auto& sample) { return !sample.runningDigest; });
            log::error("Native online stage {} could not bind: audio epoch {}, digest {}",
                       destination->name, candidate->scene.recordedAudioEpoch(),
                       digest                             ? "ready"
                       : missing == profile.samples.end() ? "unavailable"
                                                          : missing->owner);
            fail(Failure::Scene);
            return false;
        }
        if (!applyDrops(*candidate)) {
            fail(Failure::Scene);
            return false;
        }
        level = std::move(candidate);
    }
    if (!towerShop.openFor(*device, services, level->scene, session->seats())) {
        fail(Failure::Assets);
        return false;
    }
    epoch = next.epoch;
    requested = false;
    verdictDeadline = {};
    current = *destination;
    boundary.reset();
    joining.reset();
    outcome = NativeRollbackDriver::Status::Held;
    terminal.reset();
    if (returning) {
        secretParent.reset();
    }
    if (!match.loaded()) {
        fail(Failure::Session);
        return false;
    }
    log::info("Native online stage loaded: {} (epoch {}, peer {})", destination->name, epoch,
              match.localPeer());
    return true;
}

bool NativeOnlinePlay::Data::applyDrops(Level& target) {
    for (const auto& drop : session->match().dropsFor(session->match().context().epoch)) {
        if (!target.driver.suspend(drop.peer, drop.tick)) {
            return false;
        }
    }
    return true;
}

}
