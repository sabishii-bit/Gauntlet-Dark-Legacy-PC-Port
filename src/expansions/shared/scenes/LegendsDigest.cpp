#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "expansions/dreamcast/level/LegendsDreamcastCoinRoomStrategy.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace gdl::game {
namespace {

template <class Range, class Append>
void sequence(NativeStateDigest& digest, const Range& values, Append append) {
    digest.wide(values.size());
    for (const auto& value : values) {
        append(value);
    }
}

}

bool LegendsLevel::appendImportedDigest(NativeStateDigest& digest) const {
    digest.string("LegendsLevel/2");
    digest.values(m_destination, m_departureFailed, m_departureSeconds, m_bossDefeated,
                  m_bossDepartureSeconds, m_dreamcastVisit, m_playerStart);
    digest.values(camera(), cameraAttention(), opponentsReady(), m_cameraReady, m_ceremonyParty);
    digest.values(m_sumner, m_podiumContacts, m_hintProgress, m_interactionButtons, m_shopRequested,
                  m_historyMilestone, m_endingPageOwed, m_dialogueOpen, m_dialogue.has_value());
    digest.fields<5>(*m_advice);
    digest.values(static_cast<u8>(m_heldClassesGranted.to_ulong()), m_secretClasses,
                  m_coinRoomReturn, m_openingVoice, m_coinRoomStarted, m_secretEntry.has_value(),
                  m_xrayReveals);
    if (m_secretEntry) {
        digest.fields<4>(*m_secretEntry);
    }
    sequence(digest, m_classUnlocks, [&](const auto& unlock) { digest.fields<2>(unlock); });
    digest.flag(m_coinRoom != nullptr);
    if (m_coinRoom) {
        digest.fields<3>(m_coinRoom->challenge());
        digest.values(m_coinRoom->exit(), m_coinRoom->unlockable());
        if (const auto* coins =
                dynamic_cast<const LegendsDreamcastCoinRoomStrategy*>(m_coinRoom.get())) {
            digest.value(coins->coinsLeft());
        }
    }
    if (m_dialogue) {
        digest.values(m_dialogue->player, m_dialogue->gateways.has_value());
        if (m_dialogue->gateways) {
            digest.fields<2>(*m_dialogue->gateways);
        }
        sequence(digest, m_dialogue->topics, [&](const auto& topic) { digest.value(topic.code); });
    }
    digest.values(m_blasts, m_trapArmor, m_trapDamageScale);
    sequence(digest, m_visitors, [&](const auto& visitor) { digest.fields<7>(visitor); });
    sequence(digest, m_hazardHits, [&](const auto& hit) {
        digest.values(hit.player, hit.damage, hit.pierces, hit.poison, hit.armorAbsorbed);
        digest.fields<2>(hit.impact);
    });
    sequence(digest, m_pickups, [&](const auto& pickup) {
        digest.value(pickup.player);
        digest.fields<4>(pickup.offer);
        digest.fields<8>(pickup.taking);
        digest.values(pickup.name, pickup.scrollPages, pickup.scrollKeys,
                      pickup.coinCount.has_value(), pickup.helpText, pickup.scrollStyle);
        if (pickup.coinCount) {
            digest.fields<3>(*pickup.coinCount);
        }
    });
    adapter().appendSimulationDigest(digest);
    return digest.good();
}

void LegendsSceneAdapter::appendSimulationDigest(NativeStateDigest& digest) const {
    digest.string("LegendsSceneAdapter/3");
    digest.values(m_platform, m_playerCount, m_partyProgress, m_progressInitialized,
                  m_portalDeparture, m_waitForPortalExit, m_bossRewardsReleased,
                  m_deathAdvicePending);
    digest.values(m_worldMovement, m_dreamcastMovement, m_dreamcastScenery, m_dreamcastFalling,
                  m_hiddenWorldObjects);
    const auto riderFigures = [&](const NativeRider& rider) {
        digest.value(rider.owner);
        sequence(digest, rider.figures, [&](const auto& figure) { digest.value(figure.index); });
    };
    sequence(digest, m_nativeRiders, [&](const auto& rider) {
        digest.value(rider.appliedOffset);
        riderFigures(rider);
    });
    sequence(digest, m_dreamcastRiders, [&](const auto& rider) {
        digest.value(rider.applied);
        riderFigures(rider.contents);
    });
    digest.wide(m_scenery.definitions().size());
    for (usize i = 0; i < m_scenery.definitions().size(); ++i) {
        digest.value(m_scenery.health(i));
    }
    digest.values(m_hiddenFixtures, m_heldFixtures, m_pickupFigures);
    sequence(digest, m_fixtures, [&](const auto& figure) {
        const auto pose = figure.presentation();
        digest.values(figure.transform(), figure.sequence(), figure.finished(), pose.poseSequence,
                      pose.poseFrame, pose.meshSequence, pose.meshFrame);
    });
    digest.values(m_lootSelectors, m_dreamcastLoot);
    sequence(digest, m_pickups, [&](const auto& item) {
        digest.values(item.nativeIndex, item.position, item.active, item.collected,
                      item.award.has_value(), item.coin, item.takenWhenFull);
        digest.fields<4>(item.offer);
        if (item.award) {
            digest.fields<2>(*item.award);
        }
    });
    sequence(digest, m_floorSelectors, [&](const auto& selector) {
        digest.values(selector.slot, selector.pickup, selector.selected, selector.activeFigure);
    });
    sequence(digest, m_containers, [&](const auto& container) {
        digest.values(container.state, container.pickup, container.selector, container.death,
                      container.dreamcastContents, container.blastSeconds, container.xrayShown,
                      container.openingFigure, container.brokenFigure, container.openingSequence,
                      container.brokenSequence);
    });
    sequence(digest, m_gates, [&](const auto& gate) { digest.value(gate.state); });
    sequence(digest, m_deaths, [&](const auto& death) {
        digest.values(death.active, death.state.nativeIndex(), death.state.position(),
                      death.state.pending(), death.state.released());
    });
    digest.values(m_trapView, m_dreamcastTrapCooldowns);
    sequence(digest, m_secretIcons, [&](const auto& icon) {
        digest.values(icon.nativeIndex(), icon.map(), icon.position(), icon.used());
    });
    sequence(digest, m_traps, [&](const auto& trap) { digest.value(trap.state); });
    sequence(digest, m_dreamcastTraps, [&](const auto& trap) { digest.value(trap.state); });
    sequence(digest, m_trapHits, [&](const auto& hit) {
        digest.values(hit.nativeIndex, hit.player, hit.damage, hit.pierces, hit.position);
        digest.fields<2>(hit.impact);
    });
    sequence(digest, m_fixtureEvents, [&](const auto& event) { digest.fields<12>(event); });
    sequence(digest, m_arenaRocks, [&](const auto& rock) {
        digest.values(rock.health, rock.armor, rock.tier, rock.dormant, rock.activationDelay);
    });
    sequence(digest, m_bossRewards, [&](const auto& reward) {
        digest.values(reward.pickup, reward.flying, reward.released);
        digest.fields<4>(reward.motion);
    });
    sequence(digest, m_portals, [&](const auto& portal) {
        digest.values(portal.nativeIndex, portal.destination, portal.map, portal.position);
    });
    sequence(digest, m_dreamcastPortals, [&](const auto& portal) {
        digest.values(portal.nativeIndex, portal.map, portal.position);
    });
    const auto motion = [&](const auto& portal) { digest.values(portal.enabled, portal.motion); };
    sequence(digest, m_portalPresentation, motion);
    sequence(digest, m_dreamcastPortalPresentation, motion);
    digest.values(m_towerCeremony, m_towerPortals, m_towerGesture, m_tower.has_value());
    if (m_tower) {
        digest.values(m_tower->activeSumner, m_tower->activePodium, m_tower->random);
    }
    sequence(digest, m_towerDoors, [&](const auto& door) { digest.value(door.motion.state()); });
}

}
