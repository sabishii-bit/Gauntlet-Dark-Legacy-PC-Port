#include <algorithm>
#include <memory>
#include <optional>
#include <ranges>
#include <vector>

#include "engine/core/Types.h"
#include "engine/world/TextureAnimator.h"

#include "expansions/shared/scenes/LegendsLocalValues.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace gdl::game {
namespace {

template <class Row, auto... Members> class LocalRows {
public:
    void save(const std::vector<Row>& rows) {
        m_saved.resize(rows.size());
        for (usize i = 0; i < rows.size(); ++i) {
            m_saved[i].save(rows[i]);
        }
    }

    bool matches(const std::vector<Row>& rows) const { return m_saved.size() == rows.size(); }

    void restore(std::vector<Row>& rows) const {
        for (usize i = 0; i < rows.size(); ++i) {
            m_saved[i].restore(rows[i]);
        }
    }

private:
    std::vector<LegendsLocalValues<Row, Members...>> m_saved;
};

}

class LegendsAdapterMemento {
    using Motion = LegendsDreamcastWorldMotion;
    using Track = Motion::Track;
    using Wall = LegendsDreamcastScenery::Wall;
    using Loot = LegendsLootSelectors;
    using Slot = Loot::Slot;
    using Switch = Motion::Switch;
    using DreamcastLoot = LegendsDreamcastLoot;
    using Eruption = LegendsBossEruption;

    LegendsLocalValues<LegendsWorldMotion, &LegendsWorldMotion::m_motion,
                       &LegendsWorldMotion::m_falls, &LegendsWorldMotion::m_supportingObjects,
                       &LegendsWorldMotion::m_sounding>
        m_movement;
    LegendsLocalValues<LegendsScenery, &LegendsScenery::m_health, &LegendsScenery::m_flash>
        m_scenery;
    std::vector<s32> m_cursors;
    f64 m_fraction = 0;
    LocalRows<Slot, &Slot::active, &Slot::selected, &Slot::waiting> m_slots;
    LegendsLocalValues<DreamcastLoot, &DreamcastLoot::m_seed, &DreamcastLoot::m_fraction>
        m_dreamcastLoot;
    LegendsLocalValues<Eruption, &Eruption::m_age, &Eruption::m_previousAge, &Eruption::m_started>
        m_eruption;
    LegendsLocalValues<Motion, &Motion::m_targets, &Motion::m_lightning, &Motion::m_lightningRandom,
                       &Motion::m_world, &Motion::m_previous, &Motion::m_support>
        m_dreamcastMovement;
    LocalRows<Switch, &Switch::active, &Switch::cooldown> m_switches;
    LocalRows<Track, &Track::frame, &Track::running, &Track::reverse, &Track::once> m_tracks;
    LocalRows<Wall, &Wall::health, &Wall::flash> m_walls;
    bool m_hasMotion = false;

public:
    void save(const LegendsWorldMotion& world, const LegendsScenery& objects, const Loot& items,
              const DreamcastLoot& contents, const Eruption& entrance,
              const std::optional<Motion>& motion, const LegendsDreamcastScenery& destructibles) {
        m_movement.save(world);
        m_scenery.save(objects);
        m_cursors.resize(items.m_cursors.size());
        std::ranges::copy(std::views::values(items.m_cursors), m_cursors.begin());
        m_fraction = items.m_fraction;
        m_slots.save(items.m_slots);
        m_dreamcastLoot.save(contents);
        m_eruption.save(entrance);
        m_hasMotion = motion.has_value();
        if (motion) {
            m_dreamcastMovement.save(*motion);
            m_switches.save(motion->m_switches);
            m_tracks.save(motion->m_tracks);
        }
        m_walls.save(destructibles.m_walls);
    }

    bool matches(const Loot& items, const std::optional<Motion>& motion,
                 const LegendsDreamcastScenery& destructibles) const {
        return m_cursors.size() == items.m_cursors.size() && m_slots.matches(items.m_slots) &&
               m_hasMotion == motion.has_value() && m_walls.matches(destructibles.m_walls) &&
               (!motion ||
                (m_tracks.matches(motion->m_tracks) && m_switches.matches(motion->m_switches)));
    }

    void restore(LegendsWorldMotion& world, LegendsScenery& objects, Loot& items,
                 DreamcastLoot& contents, Eruption& entrance, std::optional<Motion>& motion,
                 LegendsDreamcastScenery& destructibles) const {
        m_movement.restore(world);
        m_scenery.restore(objects);
        std::ranges::copy(m_cursors, std::views::values(items.m_cursors).begin());
        items.m_fraction = m_fraction;
        m_slots.restore(items.m_slots);
        m_dreamcastLoot.restore(contents);
        m_eruption.restore(entrance);
        world.m_soundEvents.clear();
        if (motion) {
            m_dreamcastMovement.restore(*motion);
            m_switches.restore(motion->m_switches);
            m_tracks.restore(motion->m_tracks);
            motion->m_soundEvents.clear();
        }
        m_walls.restore(destructibles.m_walls);
    }
};

class LegendsSceneAdapter::Memento {
    using Scene = LegendsSceneAdapter;
    using Container = ContainerPresentation;

    LegendsLocalValues<Scene, &Scene::m_fixtures, &Scene::m_hiddenFixtures, &Scene::m_heldFixtures,
                       &Scene::m_fixtureOpacity, &Scene::m_nativeScrolls>
        m_figures;
    LegendsLocalValues<Scene, &Scene::m_traps, &Scene::m_trapHits, &Scene::m_trapView,
                       &Scene::m_dreamcastTraps, &Scene::m_dreamcastTrapCooldowns,
                       &Scene::m_fixtureEvents>
        m_hazards;
    LegendsLocalValues<Scene, &Scene::m_deaths, &Scene::m_deathAdvicePending, &Scene::m_pickups,
                       &Scene::m_pickupFigures, &Scene::m_floorSelectors, &Scene::m_gates,
                       &Scene::m_obelisks, &Scene::m_dreamcastObelisks>
        m_items;
    LegendsLocalValues<Scene, &Scene::m_bossRewards, &Scene::m_bossRewardsReleased,
                       &Scene::m_arenaRocks, &Scene::m_dreamcastBossEntrance,
                       &Scene::m_generatorPresentation>
        m_enemies;
    LegendsLocalValues<Scene, &Scene::m_secretIcons, &Scene::m_portals,
                       &Scene::m_portalPresentation, &Scene::m_dreamcastPortals,
                       &Scene::m_dreamcastPortalPresentation, &Scene::m_portalDeparture,
                       &Scene::m_waitForPortalExit, &Scene::m_towerPortals>
        m_portals;
    LegendsLocalValues<Scene, &Scene::m_tower, &Scene::m_towerCeremony, &Scene::m_towerGesture,
                       &Scene::m_towerDoors, &Scene::m_partyProgress, &Scene::m_progressInitialized>
        m_tower;
    LegendsLocalValues<Scene, &Scene::m_hiddenWorldObjects, &Scene::m_worldObjectOpacity,
                       &Scene::m_dreamcastFalling, &Scene::m_switchPresentation,
                       &Scene::m_dreamcastSwitches>
        m_world;
    LocalRows<NativeRider, &NativeRider::appliedOffset, &NativeRider::figures> m_riders;
    LocalRows<DreamcastRider, &DreamcastRider::applied, &DreamcastRider::contents>
        m_dreamcastRiders;
    LocalRows<Container, &Container::state, &Container::openingFigure, &Container::brokenFigure,
              &Container::pickup, &Container::death, &Container::blastSeconds,
              &Container::openingSequence, &Container::brokenSequence,
              &Container::dreamcastContents, &Container::xrayShown>
        m_containers;
    LegendsAdapterMemento m_helpers;
    TextureAnimator::Clock m_worldClock;
    std::vector<TextureAnimator::Clock> m_archiveClocks;
    std::weak_ptr<const u8> m_binding;

public:
    bool matches(const Scene& scene) const {
        return scene.m_localBinding && m_binding.lock() == scene.m_localBinding &&
               m_archiveClocks.size() == scene.m_archiveMotion.size() &&
               m_riders.matches(scene.m_nativeRiders) &&
               m_dreamcastRiders.matches(scene.m_dreamcastRiders) &&
               m_containers.matches(scene.m_containers) &&
               m_helpers.matches(scene.m_lootSelectors, scene.m_dreamcastMovement,
                                 scene.m_dreamcastScenery);
    }

    void save(const Scene& scene) {
        m_binding.reset();
        m_figures.save(scene);
        m_hazards.save(scene);
        m_items.save(scene);
        m_enemies.save(scene);
        m_portals.save(scene);
        m_tower.save(scene);
        m_world.save(scene);
        m_riders.save(scene.m_nativeRiders);
        m_dreamcastRiders.save(scene.m_dreamcastRiders);
        m_containers.save(scene.m_containers);
        m_helpers.save(scene.m_worldMovement, scene.m_scenery, scene.m_lootSelectors,
                       scene.m_dreamcastLoot, scene.m_bossEruption, scene.m_dreamcastMovement,
                       scene.m_dreamcastScenery);
        m_worldClock = scene.m_worldMotion.clock();
        m_archiveClocks.resize(scene.m_archiveMotion.size());
        for (usize i = 0; i < m_archiveClocks.size(); ++i) {
            m_archiveClocks[i] = scene.m_archiveMotion[i].animation.clock();
        }
        m_binding = scene.m_localBinding;
    }

    void restore(Scene& scene) const {
        m_figures.restore(scene);
        m_hazards.restore(scene);
        m_items.restore(scene);
        m_enemies.restore(scene);
        m_portals.restore(scene);
        m_tower.restore(scene);
        m_world.restore(scene);
        m_riders.restore(scene.m_nativeRiders);
        m_dreamcastRiders.restore(scene.m_dreamcastRiders);
        m_containers.restore(scene.m_containers);
        m_helpers.restore(scene.m_worldMovement, scene.m_scenery, scene.m_lootSelectors,
                          scene.m_dreamcastLoot, scene.m_bossEruption, scene.m_dreamcastMovement,
                          scene.m_dreamcastScenery);
        scene.m_worldMotion.restoreClock(m_worldClock);
        for (usize i = 0; i < m_archiveClocks.size(); ++i) {
            scene.m_archiveMotion[i].animation.restoreClock(m_archiveClocks[i]);
        }
        if (scene.m_dreamcastTower) {
            scene.m_dreamcastTower->synchronize(scene.m_partyProgress);
        }
        scene.m_fixtureIdentities.clear();
        scene.m_soundEvents.clear();
        scene.m_obeliskSpeechEvents.clear();
    }
};

void LegendsSceneAdapter::saveLocal(std::shared_ptr<Memento>& saved) const {
    if (!saved || saved.use_count() != 1 || !saved->matches(*this)) {
        saved = std::make_shared<Memento>();
    }
    saved->save(*this);
}

bool LegendsSceneAdapter::canRestoreLocal(const Memento& saved) const {
    return saved.matches(*this);
}

bool LegendsSceneAdapter::restoreLocal(const Memento& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    saved.restore(*this);
    return true;
}

}
