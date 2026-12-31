#include "game/scenes/ThingPlacementFacade.h"

#include <optional>
#include <string_view>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/console/SpawnRequest.h"
#include "game/critters/CombatantKind.h"
#include "game/enemies/Generators.h"
#include "game/level/LevelCatalog.h"
#include "game/level/TowerAccess.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PlacementStance.h"

namespace gdl::game {
namespace {

using Kind = SpawnRequest::Kind;

constexpr f32 kProbeLift = 3.0f;
constexpr f32 kProbeAbove = 3.0f;
constexpr f32 kProbeBelow = 10.0f;
constexpr std::string_view kBroodRecord = "SPECIAL";

char costumeRealmOf(const std::optional<LevelRef>& lender) {
    return lender && !lender->name.empty() ? lender->name.front() : '\0';
}

} // namespace

std::optional<f32> ThingPlacementFacade::floorUnder(const Vec3& spot) const {
    const auto floor =
        m_stage.collision().floorAt(spot + Vec3{0.0f, kProbeLift, 0.0f}, kProbeAbove, kProbeBelow);
    return floor ? std::optional{floor->y} : std::nullopt;
}

bool ThingPlacementFacade::warmGreatOne(const SpawnRequest& thing,
                                        const std::optional<LevelRef>& lender) {
    return m_stage.warmGreatOne(thing.critter, thing.form, costumeRealmOf(lender));
}

ThingPlacementFacade::Outcome ThingPlacementFacade::place(const SpawnRequest& thing,
                                                          const std::optional<LevelRef>& lender,
                                                          const PlacementStance& stance, s32 most) {
    if (most <= 0) {
        return {.kind = thing.kind};
    }
    switch (thing.kind) {
    case Kind::Enemy: return placeRow(thing, lender, stance, most);
    case Kind::Critter: return placeGreatOne(thing, lender, stance);
    case Kind::Generator: return placeGenerator(thing, lender, stance);
    case Kind::Item: return placePickup(thing, lender, stance);
    case Kind::Object: return placeObject(thing, lender, stance);
    case Kind::Thing: break;
    }
    if (!lender) {
        if (const Outcome pickup = placePickup(thing, lender, stance); pickup.placed > 0) {
            return pickup;
        }
    }
    return placeObject(thing, lender, stance);
}

Vec3 ThingPlacementFacade::footing(const PlacementStance& stance, s32 index) const {
    Vec3 spot = stance.spot(index);
    spot.y = floorUnder(spot).value_or(spot.y);
    return spot;
}

ThingPlacementFacade::Outcome ThingPlacementFacade::placeRow(const SpawnRequest& thing,
                                                             const std::optional<LevelRef>& lender,
                                                             const PlacementStance& stance,
                                                             s32 most) {
    Outcome outcome{.kind = Kind::Enemy};
    const auto views = m_stage.opponentViews();
    for (s32 i = 0; i < thing.count && outcome.placed < most && m_stage.spawnRoom(); ++i) {
        const bool stood = m_stage.loadEnemyKind(thing.enemyKind) &&
                           m_stage.spawnEnemy({.kind = thing.enemyKind,
                                               .tier = thing.tier,
                                               .position = footing(stance, i),
                                               .direction = stance.facing,
                                               .placed = true},
                                              views);
        outcome.placed += counted(stood) ? 1 : 0;
    }
    outcome.voiceless = outcome.placed > 0 && voiceless(lender);
    return outcome;
}

ThingPlacementFacade::Outcome
ThingPlacementFacade::placeGreatOne(const SpawnRequest& thing,
                                    const std::optional<LevelRef>& lender,
                                    const PlacementStance& stance) {
    const Vec3 spot = footing(stance, 0);
    const char realm = costumeRealmOf(lender);
    std::optional<s32> id;
    switch (thing.critter) {
    case CombatantKind::Golem: id = m_stage.spawnGolem(spot, stance.yaw, realm); break;
    case CombatantKind::General: id = m_stage.spawnGeneral(spot, stance.yaw, 0, realm); break;
    case CombatantKind::Gargoyle:
        id = m_stage.spawnGargoyle(spot, stance.yaw, thing.form, realm);
        break;
    case CombatantKind::Unknown:
    case CombatantKind::Boss: break;
    }
    return {.kind = Kind::Critter, .placed = counted(id.has_value()) ? 1 : 0};
}

ThingPlacementFacade::Outcome
ThingPlacementFacade::placeGenerator(const SpawnRequest& thing,
                                     const std::optional<LevelRef>& lender,
                                     const PlacementStance& stance) {
    Outcome outcome{.kind = Kind::Generator};
    s32 kind = thing.enemyKind;
    const LevelRef* source = nullptr;
    const ItemInfo* record = nullptr;
    if (thing.brood) {
        const s32 realm = lender ? lender->realmId : m_stage.level().realmId;
        if (realm != TowerAccess::kTempleWorld && realm != TowerAccess::kUnderworldWorld) {
            outcome.refusal = Refusal::BroodRealm;
            return outcome;
        }
        kind =
            realm == TowerAccess::kTempleWorld ? Generators::kTempleBrood : Generators::kHellBrood;
        if (lender) {
            source = &*lender;
            if (!m_stage.borrowItems(*source)) {
                outcome.refusal = Refusal::LenderItems;
                return outcome;
            }
            const WorldLayout* layout = m_stage.borrowLayout(*source);
            outcome.layoutMissing = layout == nullptr;
            record = layout != nullptr ? generatorRecord(*layout, kBroodRecord) : nullptr;
        }
    }
    const auto id =
        m_stage.spawnGenerator(kind, thing.tier, footing(stance, 0), stance.yaw, source, record);
    outcome.placed = counted(id.has_value()) ? 1 : 0;
    outcome.voiceless = outcome.placed > 0 && voiceless(lender);
    return outcome;
}

ThingPlacementFacade::Outcome
ThingPlacementFacade::placePickup(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                                  const PlacementStance& stance) {
    Outcome outcome{.kind = Kind::Item};
    if (lender) {
        outcome.refusal = Refusal::LentPickup;
        return outcome;
    }
    outcome.placed = counted(m_stage.placeItem(thing.name, footing(stance, 0))) ? 1 : 0;
    return outcome;
}

ThingPlacementFacade::Outcome
ThingPlacementFacade::placeObject(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                                  const PlacementStance& stance) {
    const LevelRef& source = lender ? *lender : m_stage.level();
    const bool stood = m_stage.spawnObject(source, thing.name, footing(stance, 0), stance.yaw);
    return {.kind = Kind::Object, .placed = counted(stood) ? 1 : 0};
}

bool ThingPlacementFacade::counted(bool placed) {
    if (placed) {
        m_stage.countSpawn();
    }
    return placed;
}

bool ThingPlacementFacade::voiceless(const std::optional<LevelRef>& lender) {
    return lender && !m_stage.borrowVoices(*lender);
}

} // namespace gdl::game
