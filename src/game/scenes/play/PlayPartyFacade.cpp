#include "game/scenes/play/PlayPartyFacade.h"

#include <algorithm>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"

#include "game/characters/NameCheats.h"
#include "game/party/PartyMotion.h"
#include "game/party/PartyRecords.h"

namespace gdl::game {
void PlayPartyFacade::spawnParty(std::span<const PartyMember> party, const PlayOptions& options) {
    const WorldLocator* start =
        m_session.world()->arrivalPoint(options.arrivalWorld, &m_session.towerAccess());
    Vec3 origin{0.0f, 0.0f, 0.0f};
    f32 yaw = 0.0f;
    if (start != nullptr) {
        origin = start->position;
        yaw = start->rotation.y;
    } else if (!options.position.has_value()) {
        log::warn("Tower: no entrance start point; the party stands at the origin");
    }
    origin = options.position.value_or(origin);
    yaw = options.yaw.value_or(yaw);
    const Vec3 sideways{portable::cos(yaw), 0.0f, -portable::sin(yaw)};
    const f32 first = -0.5f * static_cast<f32>(party.size() - 1) * PartyMotion::kStartSpacing;
    players.reserve(party.size());
    for (usize i = 0; i < party.size(); ++i) {
        const PartyMember& member = party[i];
        CharacterSave save = member.save;
        applyNameCheats(save);
        PlayerRuntime runtime;
        const Vec3 position =
            origin + sideways * (first + static_cast<f32>(i) * PartyMotion::kStartSpacing);
        runtime.actor.spawn(member.player, save, classes.stats(save.character), position, yaw);
        auto& progress = runtime.actor.save().progress();
        progress.promotedLevel = progress.appearanceLevel();
        runtime.actor.settle(m_session.world()->collision());
        runtime.slot = member.slot;

        runtime.life = member.fallen && !m_session.world()->isTower() ? PlayerLife::InTower
                                                                      : PlayerLife::Standing;
        runtime.entrySave = save;

        if (!m_session.world()->isTower()) {
            runtime.resultsCheckpoint = member.resultsCheckpoint;
        }
        runtime.turbo.add(member.turbo);
        runtime.helpHeard = member.helpHeard;
        std::ranges::sort(runtime.helpHeard);
        players.push_back(std::move(runtime));
    }
}

std::optional<std::filesystem::path> PlayPartyFacade::seatFigureDirectory(s32 seat) const {
    for (const PlayerRuntime& runtime : players) {
        if (runtime.actor.player() == seat && runtime.figure != nullptr) {
            return runtime.figure->directory();
        }
    }
    return std::nullopt;
}

bool PlayPartyFacade::weaponHeld(s32 player) const {
    for (const PlayerRuntime& runtime : players) {
        if (runtime.actor.player() == player && runtime.figure != nullptr) {
            const bool hidden = runtime.move.weaponHidden();
            return runtime.figure->heldWeaponBound() && !hidden;
        }
    }
    return false;
}

bool PlayPartyFacade::fallen(s32 player) const {
    const auto* member = runtime(player);
    return member != nullptr && member->life != PlayerLife::Standing;
}

const TurboMeter* PlayPartyFacade::turboMeter(s32 player) const {
    const auto* member = runtime(player);
    return member == nullptr ? nullptr : &member->turbo;
}

void PlayPartyFacade::awardExperience(s32 player, s32 amount, bool kill) {
    PartyRecords::award(players, player, amount, kill, m_session.world()->level());
}

CharacterSave* PlayPartyFacade::liveSave(s32 player) {
    for (PlayerRuntime& runtime : players) {
        if (runtime.actor.player() == player) {
            return &runtime.actor.save();
        }
    }
    return nullptr;
}

void PlayPartyFacade::restat(s32 player) {
    for (PlayerRuntime& runtime : players) {
        if (runtime.actor.player() == player) {
            runtime.actor.restat(classes.stats(runtime.actor.save().character));
        }
    }
}

std::vector<LevelResults> PlayPartyFacade::levelResults() const {
    return PartyRecords::results(players);
}

std::vector<PartyMember> PlayPartyFacade::party() const {
    auto party = PartyRecords::members(players);
    if (m_session.world() != nullptr && m_session.world()->isTower()) {
        for (auto& member : party) {
            member.resultsCheckpoint.reset();
        }
    }
    return party;
}

std::vector<PartyMember> PlayPartyFacade::abandonedParty(std::span<const PartyMember> party) const {
    return PartyRecords::abandoned(players, party);
}

std::vector<PortalVisitor>
PlayPartyFacade::portalVisitors(const SessionInputs::Frame* inputs) const {
    std::vector<PortalVisitor> standing;
    standing.reserve(players.size());
    for (usize i = 0; i < players.size(); ++i) {
        if (!isDown(i) && !players[i].ghost) {
            const auto player = static_cast<usize>(players[i].actor.player());
            standing.push_back(PortalVisitor{
                players[i].actor.position(), players[i].actor.radius(), static_cast<s32>(i),
                inputs != nullptr && (player >= inputs->size() || !(*inputs)[player].move.any())});
        }
    }
    return standing;
}

void PlayPartyFacade::setSaveSlot(s32 player, std::optional<usize> slot) {
    for (auto& runtime : players) {
        if (runtime.actor.player() == player) {
            runtime.slot = slot;
            return;
        }
    }
}

PlayOptions PlayPartyFacade::reentry() const {
    PlayOptions options;
    if (!m_session.isOpen() || m_session.world() == nullptr || !m_session.world()->isTower()) {
        return options;
    }

    options.welcome = false;
    options.gatewayScroll = false;

    Vec3 total{0.0f};
    s32 standing = 0;
    for (const PlayerRuntime& runtime : players) {
        if (runtime.life == PlayerLife::Standing) {
            total += runtime.actor.position();
            ++standing;
        }
    }
    if (standing > 0) {
        const u32 marker = LevelWorld::closestTowerMarker(
            m_session.world()->layout(), total / static_cast<f32>(standing), TowerAccess{party()});

        options.arrivalWorld = static_cast<u32>(TowerAccess::kMarkerWorlds[marker]);
    }
    return options;
}

const PlayerActor* PlayPartyFacade::actor(s32 player) const {
    const auto* member = runtime(player);
    return member == nullptr ? nullptr : &member->actor;
}

const PlayerAnimator* PlayPartyFacade::animator(s32 player) const {
    const auto* member = runtime(player);
    if (member == nullptr || !member->figure || !member->figure->animator().bound()) {
        return nullptr;
    }
    return &member->figure->animator();
}

s32 PlayPartyFacade::familiarTier(s32 player) const {
    const auto* member = runtime(player);
    return member && member->figure ? member->figure->familiarTier() : 0;
}

usize PlayPartyFacade::standingCount() const {
    return static_cast<usize>(std::ranges::count_if(
        players, [](const PlayerRuntime& player) { return player.life == PlayerLife::Standing; }));
}
}
