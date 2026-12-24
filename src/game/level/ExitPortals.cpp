#include "game/level/ExitPortals.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/AssetScope.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "game/level/ItemSupport.h"
#include "game/level/LFCampaign.h"
#include "game/level/NativeStateResources.h"

namespace gdl::game {

namespace {

constexpr f32 kTicksPerSecond = 60.0f;
constexpr usize kTagAt = 4; ///< where an exit's parameters keep its two characters

template <class T>
constexpr bool kExtraPortalMember = requires {
    T{ExitPortals::Contact{},
      bool{},
      bool{},
      f32{},
      std::optional<Vec3>{},
      ItemFigure{},
      s32{},
      s32{},
      TreePose{},
      AnimationPlayer{},
      {}};
};

} // namespace

void ExitPortals::appendBinding(NativeStateDigest& digest) const {
    digest.string("ExitPortals.native.1");
    digest.resource(m_tree);
    digest.resource(m_collision);
    digest.value(m_sequences);
    digest.wide(m_portals.size());
    for (const auto& portal : m_portals) {
        digest.resource(portal.archive);
        digest.values(portal.tag, portal.destination);
    }
}

void ExitPortals::appendPortal(NativeStateDigest& digest, const PortalState& state) {
    static_assert(requires {
        PortalState{Contact{},    bool{}, bool{}, f32{},      std::optional<Vec3>{},
                    ItemFigure{}, s32{},  s32{},  TreePose{}, AnimationPlayer{}};
    });
    static_assert(!kExtraPortalMember<PortalState>);
    digest.fields<8>(static_cast<const Contact&>(state));
    digest.values(state.consumed, state.shut, state.alpha, state.departurePosition, state.icon,
                  state.action, state.ticksLeft, state.pose, state.player);
}

void ExitPortals::appendWaiting(NativeStateDigest& digest, const Waiting& state) {
    const auto& [waiting, visitors] = state;
    digest.value(waiting);
    digest.wide(visitors.size());
    for (const auto& visitor : visitors) {
        digest.fields<2>(visitor);
    }
}

bool ExitPortals::appendNativeDigest(NativeStateDigest& digest) const {
    appendBinding(digest);
    appendWaiting(digest, m_wait);
    for (const auto& portal : m_portals) {
        appendPortal(digest, portal);
    }
    return digest.good();
}

bool ExitPortals::appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& saved) const {
    if (!canRestoreLocal(saved)) {
        digest.invalidate();
        return false;
    }
    const auto& [portals, waiting, owner, binding] = saved;
    appendBinding(digest);
    appendWaiting(digest, waiting);
    for (const auto& portal : portals) {
        appendPortal(digest, portal);
    }
    return digest.good();
}

bool ExitPortals::registerNativeResources(NativeStateResources& resources) const {
    for (const auto& portal : m_portals) {
        if ((portal.archive && !resources.refreshArchive(*portal.archive)) ||
            !portal.icon.registerNativeResources(resources)) {
            return false;
        }
    }
    return resources.good();
}

void ExitPortals::saveLocal(LocalSnapshot& saved) const {
    saved.m_owner = this;
    saved.m_binding = m_checkpointBinding;
    saved.m_waiting = m_wait;
    saved.m_portals.resize(m_portals.size());
    for (usize i = 0; i < m_portals.size(); ++i) {
        saved.m_portals[i] = static_cast<const PortalState&>(m_portals[i]);
    }
}

bool ExitPortals::canRestoreLocal(const LocalSnapshot& saved) const {
    const auto binding = saved.m_binding.lock();
    return saved.m_owner == this && binding && binding == m_checkpointBinding &&
           saved.m_portals.size() == m_portals.size();
}

bool ExitPortals::restoreLocal(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    m_wait = saved.m_waiting;
    for (usize i = 0; i < m_portals.size(); ++i) {
        auto& portal = m_portals[i];
        static_cast<PortalState&>(portal) = saved.m_portals[i];
        if (!portal.secret && !portal.shut && portal.player.playing()) {
            portal.model.setFrame(portal.player.sequence(),
                                  static_cast<s32>(portal.player.frame()));
        }
    }
    return true;
}

std::string ExitPortals::tagOf(const ItemInstance& instance) {
    std::string tag;
    for (usize i = kTagAt; i < kTagAt + 2 && i < instance.params.size(); ++i) {
        if (instance.params[i] != 0) {
            tag.push_back(static_cast<char>(instance.params[i]));
        }
    }
    return tag;
}

s32 ExitPortals::gateOf(std::string_view tag) {
    return tag.size() >= 2 && tag[1] >= '1' && tag[1] <= '9' ? tag[1] - '1' : -1;
}

/** Puts the EXIT_OFF figure (a lone mesh of the item archives) in a portal's place and marks
 * it shut, as the original swaps the object and inactivates the item. */
void ExitPortals::shut(RenderDevice& device, Portal& portal, const AssetScope& scope) {
    portal.shut = true;
    if (const auto hit = scope.findObject(TowerAccess::kOffFigure)) {
        TreeInfo tree;
        tree.name = std::string(TowerAccess::kOffFigure);
        TreeNodeInfo node;
        node.name = tree.name;
        node.object = hit->name;
        tree.nodes.push_back(node);
        if (portal.model.bind(tree, hit->archive->models, hit->archive->textures, device)) {
            portal.archive = hit->archive;
            return;
        }
    }
    log::warn("Exit portals: no {} figure; the shut portal {} stands unseen",
              TowerAccess::kOffFigure, portal.tag);
}

std::vector<ExitPortals::Contact> ExitPortals::contacts(const WorldLayout& layout,
                                                        const WorldCollision* collision) {
    std::vector<Contact> result;
    const auto authored = itemSupportWorld(layout, collision);
    const std::vector<ItemInfo>& infos = layout.itemInfos();
    const std::vector<ItemInstance>& instances = layout.itemInstances();
    for (usize index = 0; index < instances.size(); ++index) {
        const ItemInstance& instance = instances[index];
        if (instance.info < 0 || static_cast<usize>(instance.info) >= infos.size() ||
            infos[static_cast<usize>(instance.info)].type != kExitItem) {
            continue;
        }
        const ItemInfo& info = infos[static_cast<usize>(instance.info)];
        Contact portal;
        portal.instance = static_cast<s32>(index);
        portal.secret = info.subtype == kSecretSubtype;
        portal.minPlayers = instance.minPlayers;
        portal.radius = info.radius;
        portal.position = instance.position;
        // The contact stands where the secret icon's figure does (ItemFigure::place).
        if (collision != nullptr && (info.collisionFlags & ItemInfo::kKeepsHeight) == 0) {
            portal.position.y = itemRestAt(*collision, instance.position).y;
        }
        portal.transform = itemPlacement(portal.position, instance.rotation);
        const auto* supportWorld =
            itemSupportAt(instance.position, collision, authored ? &*authored : nullptr);
        if (supportWorld != nullptr && (info.collisionFlags & ItemInfo::kKeepsHeight) == 0) {
            if (const ItemRest rest = itemRestAt(*supportWorld, instance.position); rest.floor) {
                if (const auto transform = supportWorld->objectTransform(rest.floor->object)) {
                    Vec3 position = instance.position;
                    position.y = rest.y;
                    portal.support = rest.floor->object;
                    portal.supportLocal =
                        glm::inverse(*transform) * itemPlacement(position, instance.rotation);
                }
            }
        }
        result.push_back(portal);
    }
    return result;
}

bool ExitPortals::bind(RenderDevice& device, const WorldLayout& layout, const AssetScope& scope,
                       const LevelCatalog& catalog, const WorldCollision* collision,
                       const TowerAccess* access, const LFStage* stage,
                       std::span<const PartyMember> party) {
    clear();
    m_collision = collision;
    ItemArchive* art = scope.archiveForTree(kFigure);
    const auto tree = art != nullptr ? art->trees.find(kFigure) : std::nullopt;
    if (tree.has_value()) {
        // the pointer is bound whenever the index it guards is set
        // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
        m_tree = &art->trees.tree(*tree);
        for (usize i = 0; i < kSequences.size(); ++i) {
            const auto sequence = m_tree->findSequence(kSequences[i]);
            m_sequences[i] = sequence.has_value() ? static_cast<s32>(*sequence) : -1;
        }
    }
    for (const auto& contact : contacts(layout, collision)) {
        Portal portal;
        static_cast<Contact&>(portal) = contact;
        const auto& instance = layout.itemInstances()[static_cast<usize>(portal.instance)];
        const auto& info = layout.itemInfos()[static_cast<usize>(instance.info)];
        portal.tag = tagOf(instance);
        const auto* binding = stage ? stage->exit(portal.instance) : nullptr;
        portal.authored = binding != nullptr;
        if (binding && stage->ref.isTower()) {
            // Tower paving can stand above its collision floor. Let the author place
            // the figure on the surface within a small allowance. Contact stays put.
            const f32 top = instance.position.y + ItemFigure::kFloorLift;
            portal.modelLift = std::clamp(top - portal.position.y, 0.0f, 2 * ItemFigure::kFloorLift);
        }
        portal.destination = binding ? std::optional{binding->destination} : catalog.byTag(portal.tag);
        if (portal.secret) {
            portal.icon.place(device, scope, info.name, instance, collision);
            portal.icon.play(0, ItemFigure::Playback::Loop);
        } else if ((binding && !binding->open(party)) ||
                   (access && portal.destination && (!binding || binding->stockRoute) &&
                    !access->portalOpen(portal.destination->realmId,
                                        binding ? portal.destination->index : gateOf(portal.tag)))) {
            shut(device, portal, scope);
        } else if (m_tree != nullptr && art != nullptr &&
                   portal.model.bind(*m_tree, art->models, art->textures, device)) {
            portal.archive = art;
            portal.pose.rest(*m_tree);
        }
        m_portals.push_back(std::move(portal));
    }
    for (Portal& portal : m_portals) {
        if (!portal.secret && !portal.shut) {
            advance(portal, 0);
        }
        portal.ticksLeft = 0;
    }
    if (!m_portals.empty() && m_tree == nullptr) {
        log::warn("Exit portals: no {} figure; the level's {} exits work unseen", kFigure,
                  m_portals.size());
    }
    syncFloors();
    return !m_portals.empty();
}

void ExitPortals::clear() {
    m_checkpointBinding = std::make_shared<const u8>(0);
    m_portals.clear();
    m_wait.waiting.clear();
    m_wait.visitors.clear();
    m_tree = nullptr;
    m_collision = nullptr;
    m_sequences.fill(-1);
}

void ExitPortals::syncFloors() {
    if (m_collision == nullptr) {
        return;
    }
    for (auto& portal : m_portals) {
        if (portal.support < 0) {
            continue;
        }
        portal.sync(m_collision);
        if (portal.secret) {
            portal.icon.placeAt(portal.transform);
        }
    }
}
void ExitPortals::setAlpha(std::string_view tag, f32 alpha) {
    for (auto& portal : m_portals) {
        if (portal.tag == tag) {
            portal.alpha = std::clamp(alpha, 0.0f, 1.0f);
        }
    }
}

std::vector<ExitPortals::ShutGate> ExitPortals::shutGates() const {
    std::vector<ShutGate> gates;
    for (const Portal& portal : m_portals) {
        if (!portal.authored && portal.shut && portal.destination.has_value()) {
            gates.push_back(ShutGate{portal.destination->realmId, gateOf(portal.tag)});
        }
    }
    return gates;
}

/** Starts a portal's sequence; it may not move on until the sequence has played (the waiting
 * one holds its own time). */
void ExitPortals::advance(Portal& portal, s32 action) {
    portal.action = std::clamp(action, 0, kLast);
    portal.ticksLeft = 0;
    const s32 sequence = m_sequences[static_cast<usize>(portal.action)];
    if (m_tree == nullptr || sequence < 0) {
        return;
    }
    const TreeSequenceInfo& info = m_tree->sequences[static_cast<usize>(sequence)];
    portal.player.start(info, static_cast<u32>(sequence));
    portal.pose.evaluate(*m_tree, static_cast<u32>(sequence), 0.0f);
    portal.model.setFrame(static_cast<u32>(sequence), 0);
    const f32 rate =
        info.frameRate > 0 ? static_cast<f32>(info.frameRate) : AnimationPlayer::kDefaultRate;
    const f32 seconds = static_cast<f32>(info.frames) * rate * AnimationPlayer::kRateUnit;
    portal.ticksLeft = portal.action == kWaiting
                           ? kWaitingTicks
                           : static_cast<s32>(std::ceil(seconds * kTicksPerSecond));
}

f32 ExitPortals::partyReach(std::span<const PortalVisitor> party) {
    // A larger party is given a wider portal: a unit more for each member past the first.
    return party.empty() ? 0.0f : static_cast<f32>(party.size() - 1);
}

bool ExitPortals::standsOn(const Portal& portal, const PortalVisitor& visitor, f32 extra) {
    return portal.touches(visitor, extra);
}

void ExitPortals::Contact::sync(const WorldCollision* collision) {
    if (collision != nullptr && support >= 0) {
        if (const auto current = collision->objectTransform(support)) {
            // Collision may switch off while the floor moves; children still ride it.
            transform = *current * supportLocal;
            position = Vec3{transform[3]};
        }
    }
}

bool ExitPortals::Contact::touches(const PortalVisitor& visitor, f32 extra) const {
    const Vec3 away = visitor.position - position;
    const f32 reach = radius + extra + visitor.radius;
    return away.x * away.x + away.z * away.z <= reach * reach && std::abs(away.y) <= kReach;
}

bool ExitPortals::readyToLeave(s32 partyIndex) const {
    const auto visitor = std::ranges::find(m_wait.visitors, partyIndex, &VisitorWait::partyIndex);
    return visitor != m_wait.visitors.end() && visitor->ticks >= kIdleTicks;
}

void ExitPortals::updateReadiness(s32 ticks, std::span<const PortalVisitor> party, f32 extra) {
    // do_players 0x80076ECC-0x80076EF4 shares the wait when a prior-frame
    // state4 player releases direction. DoExit then credits every on-exit peer,
    // even one still holding a direction. Resolve this before changing credit.
    const bool sharedWait = std::ranges::any_of(party, [&](const PortalVisitor& visitor) {
        return visitor.still && readyToLeave(visitor.partyIndex);
    });
    std::vector<VisitorWait> visitors;
    visitors.reserve(party.size());
    for (const PortalVisitor& visitor : party) {
        if (visitor.partyIndex < 0 || !std::ranges::any_of(m_portals, [&](const Portal& portal) {
                return !portal.secret && !portal.shut && !portal.consumed &&
                       standsOn(portal, visitor, extra);
            })) {
            continue;
        }
        const auto previous =
            std::ranges::find(m_wait.visitors, visitor.partyIndex, &VisitorWait::partyIndex);
        s32 idle = previous != m_wait.visitors.end() ? previous->ticks : 0;
        // DoExit 0x80087538-0x80087594 adds gFrameTicks and compares six.
        // Moving preserves partial credit; leaving every exit clears it.
        if (visitor.still || sharedWait) {
            idle += std::clamp(ticks, 0, kIdleTicks - idle);
        }
        visitors.push_back({visitor.partyIndex, idle});
    }
    m_wait.visitors = std::move(visitors);
}

std::optional<usize> ExitPortals::update(s32 ticks, f32 seconds,
                                         std::span<const PortalVisitor> party) {
    syncFloors();
    std::optional<usize> left;
    const f32 extra = partyReach(party);
    updateReadiness(ticks, party, extra);
    // all_players_go_to_same_level 0x80078108 rejects any active state1 player,
    // so a lit portal alone is not enough: every visitor must be ready (state4).
    const bool partyReady = std::ranges::all_of(
        party, [&](const PortalVisitor& visitor) { return readyToLeave(visitor.partyIndex); });
    for (usize index = 0; index < m_portals.size(); ++index) {
        Portal& portal = m_portals[index];
        if (portal.consumed || portal.shut) {
            continue;
        }
        if (portal.secret) {
            const auto visitor = std::ranges::find_if(party, [&](const PortalVisitor& candidate) {
                return standsOn(portal, candidate, 0);
            });
            if (shownToParty(portal.minPlayers, static_cast<s32>(party.size())) &&
                visitor != party.end()) {
                portal.departurePosition = visitor->position;
                left = index;
            }
            continue;
        }
        const auto on = static_cast<usize>(std::ranges::count_if(
            party, [&](const PortalVisitor& visitor) { return standsOn(portal, visitor, extra); }));
        const bool everyone = !party.empty() && on == party.size();
        const bool ready = portal.ticksLeft <= 0;
        if (everyone) {
            if (portal.action == kWaiting && ready) {
                // Commit travel with the column still raised. The departure owns
                // the player's sinking animation; closing here drops the glow
                // before the player has left the platform.
                if (partyReady) {
                    left = index;
                }
            } else if (ready || portal.action == 0) {
                advance(portal, portal.action == kLast ? 1 : portal.action + 1);
            }
        } else if (on > 0) {
            // Those standing on it, waiting, are told everyone must come (pmotion.c 3932).
            for (const PortalVisitor& visitor : party) {
                if (party.size() > 1 && readyToLeave(visitor.partyIndex) &&
                    standsOn(portal, visitor, extra)) {
                    m_wait.waiting.push_back(visitor.partyIndex);
                }
            }
            // Some of the party: up to the waiting sequence, and back round from past it.
            if (ready && portal.action < kWaiting) {
                advance(portal, portal.action + 1);
            } else if (ready && portal.action > kWaiting) {
                advance(portal, 0);
            }
            if (portal.action == kWaiting) {
                // Countdown starts when the last player arrives, not while the
                // partial party waits. Do not restart the looping sequence.
                portal.ticksLeft = kWaitingTicks;
            }
        } else if (portal.action > 0) {
            // Left alone it plays itself out, the waiting sequence cut short.
            if (ready || portal.action == kWaiting) {
                advance(portal, portal.action < kLast ? portal.action + 1 : 0);
            }
        }
        portal.ticksLeft = std::max(portal.ticksLeft - ticks, 0);
    }
    animate(seconds);
    return left;
}

std::optional<usize> ExitPortals::padUnder(const PortalVisitor& visitor,
                                           std::span<const PortalVisitor> party) const {
    const f32 extra = partyReach(party);
    for (usize index = 0; index < m_portals.size(); ++index) {
        const Portal& portal = m_portals[index];
        if (portal.consumed || !portal.destination.has_value()) {
            continue;
        }
        // A secret exit takes its toucher at its own radius, and only while the party sees it.
        const bool on = portal.secret
                            ? shownToParty(portal.minPlayers, static_cast<s32>(party.size())) &&
                                  standsOn(portal, visitor, 0)
                            : standsOn(portal, visitor, extra);
        if (on) {
            return index;
        }
    }
    return std::nullopt;
}

void ExitPortals::animate(f32 seconds) {
    syncFloors();
    for (Portal& portal : m_portals) {
        if (portal.secret) {
            if (!portal.consumed) {
                portal.icon.update(seconds);
            }
            continue;
        }
        if (m_tree != nullptr && portal.player.playing()) {
            const bool loops =
                portal.action == 0 || portal.action == 1 || portal.action == kWaiting;
            portal.player.advance(seconds, loops);
            portal.pose.evaluate(*m_tree, portal.player.sequence(), portal.player.frame());
            portal.model.setFrame(portal.player.sequence(),
                                  static_cast<s32>(portal.player.frame()));
        }
    }
}

std::optional<Vec3> ExitPortals::flamePosition(std::span<const PortalVisitor> party) const {
    const f32 extra = partyReach(party);
    for (const auto& visitor : party) {
        for (const auto& portal : m_portals) {
            if (!portal.shut && !portal.secret && !portal.consumed &&
                standsOn(portal, visitor, extra)) {
                return portal.position;
            }
        }
    }
    return std::nullopt;
}

void ExitPortals::draw(RenderDevice& device, const Mat4& clip, const WorldLighting& lighting,
                       const CameraFrame* camera, TreeModel::Pass pass) const {
    for (const Portal& portal : m_portals) {
        if (portal.secret) {
            if (!portal.consumed) {
                portal.icon.draw(device, clip, lighting, 1, 1, camera, pass);
            }
            continue;
        }
        if (!portal.model.bound()) {
            continue;
        }
        Mat4 model = portal.transform;
        model[3].y += portal.modelLift;
        if (portal.shut) {
            portal.model.draw(device, clip, model, lighting, {}, camera, portal.alpha,
                              pass);
        } else {
            portal.model.draw(device, clip, model, lighting, portal.pose.matrices(),
                              camera, portal.alpha, pass);
        }
    }
}

} // namespace gdl::game
