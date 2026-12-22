#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "game/characters/ClassData.h"
#include "game/characters/NameCheats.h"
#include "game/party/PartyTeleport.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMementoOriginator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
namespace {
class ArrivalAnchorStrategy {
public:
    static s32 choose(const PlayScene& scene, u32 hostSeats) {
        const auto& dialogue = scene.dialogue();
        const auto& travel = scene.travel();
        if (!scene.isOpen() || scene.world() == nullptr ||
            (scene.world()->imported() && scene.world()->imported()->travelRequested()) ||
            scene.world()->ref().isSecret() || scene.leaving() || dialogue.gateway().active() ||
            scene.gameOver().active() || travel.switchCutscene().active() || scene.spawning() ||
            dialogue.messageActive() || (dialogue.visiting() && dialogue.liveHintReader() < 0) ||
            dialogue.welcome().cutting() || travel.promotion().active() ||
            travel.relics().active()) {
            return -1;
        }
        const auto priority = [hostSeats](s32 seat) {
            return (hostSeats & (1u << seat)) != 0 ? seat : seat + PlayScene::kPlayerCount;
        };
        const auto visitors = scene.roster().portalVisitors();
        s32 selected = -1;
        for (const auto& visitor : visitors) {
            const auto& player = scene.roster().member(static_cast<usize>(visitor.partyIndex));
            const auto& actor = player.actor;
            const auto seat = actor.player();
            if (seat < 0 || seat >= PlayScene::kPlayerCount || player.departed ||
                player.capture.active() || player.combo.active() || player.transport.active() ||
                player.arrival.active() ||
                std::abs(actor.position().y - actor.floorBase()) > 0.01f ||
                (actor.floorObject() < 0 &&
                 (scene.world()->imported() == nullptr ||
                  !scene.world()->collision().floorAt(actor.position(), 0.01f, 0.01f))) ||
                player.exitWait.ticks() > 0 || dialogue.liveHintReader() == seat ||
                (player.figure && player.figure->animator().entering()) ||
                scene.portals().padUnder(visitor, visitors)) {
                continue;
            }
            if (selected < 0 || priority(seat) < priority(selected)) {
                selected = seat;
            }
        }
        return selected;
    }
};
}

bool PlayScene::canRegroup(u32 hostSeats) const {
    return ArrivalAnchorStrategy::choose(*this, hostSeats) >= 0;
}

bool PlayScene::preloadArrivals(std::span<const PartyMember> arrivals) {
    return isOpen() && world() != nullptr && m_combat->preloadArrivals(arrivals);
}

bool PlayScene::admit(std::span<const PartyMember> arrivals, u32 hostSeats) {
    const s32 anchor = ArrivalAnchorStrategy::choose(*this, hostSeats);
    if (anchor < 0 || arrivals.empty() || !preloadArrivals(arrivals)) {
        return false;
    }
    m_level->invalidateSnapshots();
    m_originator->clear();
    for (s32 seat = 0; seat < kPlayerCount; ++seat) {
        const auto found = std::ranges::find(arrivals, seat, &PartyMember::player);
        if (found == arrivals.end()) {
            continue;
        }
        m_party->admit(*found, anchor);
        const auto current = std::ranges::find_if(
            participants(), [seat](const auto& player) { return player.actor.player() == seat; });
        const auto index = static_cast<usize>(current - participants().begin());
        m_combat->forgetVisitor(index, seat);
        m_combat->setCheats(seat, {});
        m_travel->forgetVisitor(index);
        m_hudLayer->admit(seat);
        m_cameras->admit(seat, anchor);
    }
    for (const auto& arriving : arrivals) {
        m_party->beginArrival(arriving.player, anchor);
    }
    return true;
}

bool PlayPartyFacade::preloadArrivals(std::span<const PartyMember> arrivals, ItemArchive& weapons) {
    if (!m_device || !m_world || arrivals.size() > PlayOptions::kSeats ||
        joinedCount() + arrivals.size() > PlayOptions::kSeats) {
        return false;
    }
    std::array<bool, PlayOptions::kSeats> seen{};
    for (const auto& member : arrivals) {
        const auto seat = static_cast<usize>(member.player);
        const auto* live = runtime(member.player);
        if (seat >= seen.size() || seen[seat] || (live && !live->departed) || member.fallen ||
            member.save.color < 0 || member.save.color >= kColorCount ||
            static_cast<usize>(member.save.character) >= member.save.classes.size()) {
            return false;
        }
        seen[seat] = true;
        auto save = member.save;
        applyNameCheats(save);
        auto& progress = save.progress();
        progress.promotedLevel = progress.appearanceLevel();
        auto& prepared = m_staged[seat];
        if (prepared.figure && prepared.save == save) {
            continue;
        }
        auto figure =
            PlayerFigure::load(*m_device, m_level.services().unpackedRoot, save, Entrance::Skip);
        if (!figure || !figure->animator().bound()) {
            return false;
        }
        figure->setCompanionPowerups(*m_device, m_world->powerups(), progress.inventory, &weapons);
        prepared = {std::move(save), std::move(figure)};
    }
    return true;
}

void PlayPartyFacade::admit(const PartyMember& member, s32 anchor) {
    const auto& source = *runtime(anchor);
    auto& prepared = m_staged[static_cast<usize>(member.player)];
    PlayerRuntime arriving;
    arriving.actor.spawn(member.player, prepared.save, m_classes.stats(prepared.save.character),
                         source.actor.position(), source.actor.yaw());
    const auto& floor = m_world->collision();
    const auto centre = arriving.actor.followPoint() + Vec3{0, PlayerActor::kWallSphereLift, 0};
    const auto radius = floor.playerProbeRadius(arriving.actor.reach());
    const auto away = floor.resolveSphere(centre, radius) - centre;
    arriving.actor.place(source.actor.position() + Vec3{away.x, 0, away.z});
    arriving.actor.settle(floor);
    arriving.floor = source.floor;
    arriving.entrySave = arriving.actor.save();
    arriving.slot = member.slot;
    arriving.figure = std::move(prepared.figure);
    arriving.turbo.add(member.turbo);
    arriving.helpHeard = member.helpHeard;
    std::ranges::sort(arriving.helpHeard);
    arriving.nameTicks = PartyNames::kTicks;
    auto slot = std::ranges::find_if(
        m_players, [&](const auto& current) { return current.actor.player() == member.player; });
    if (slot == m_players.end()) {
        slot =
            std::ranges::find_if(m_players, [](const auto& current) { return current.departed; });
    }
    if (slot != m_players.end()) {
        m_levels.forget(slot->actor.player());
        if (slot->figure) {
            m_retired.push_back(std::move(slot->figure));
        }
        *slot = std::move(arriving);
    } else {
        m_players.push_back(std::move(arriving));
    }
    m_levels.observe(member.player, experienceLevel(prepared.save.experience()));
}

void PlayPartyFacade::beginArrival(s32 seat, s32 anchor) {
    for (auto& player : m_players) {
        if (player.actor.player() == seat) {
            player.arrival.begin(anchor, player, m_players);
            break;
        }
    }
}

void PlayPartyFacade::advanceArrivals(s32 ticks) {
    for (auto& player : m_players) {
        player.arrival.advance(ticks, player, m_players);
    }
}

void PlayCombatFacade::forgetVisitor(usize index, s32 seat) {
    m_fixtures.forgetVisitor(index);
    const s32 key = seat + 1;
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        m_opponents.enemies().holdHits(id, static_cast<usize>(key), 0);
    }
    m_opponents.critters().forgetHits(key);
    m_opponents.bosses().forgetHits(key);
}

void PlayCombatFacade::presentArrivals() {
    for (const auto& player : m_party.members()) {
        if (player.arrival.firstTick() && !player.departed) {
            const auto scope =
                m_audio.soundScope({43, 0, 1, static_cast<u8>(player.actor.player())}, 2);
            PartyTeleport::sparkle(*m_device, m_effects, m_weapons, std::span{&player, 1});
            m_audio.playEntrance();
        }
    }
}
}
