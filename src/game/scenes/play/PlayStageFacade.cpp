#include "game/scenes/play/PlayStageFacade.h"

#include <array>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/characters/Progression.h"

namespace gdl::game {
namespace {
constexpr std::string_view kTempleLight = "L1XPLIGHTRAY01";
constexpr std::string_view kClassDataDirectory = "pdata";
}

bool PlayStageFacade::open(RenderDevice& device, const GameServices& services, LevelWorld& world,
                           std::span<const PartyMember> party, const PlayOptions& options,
                           const PlaySceneLinks& links) {
    close();
    m_session.bindServices(services, links);
    m_combat.openMechanics(services, world.isTower());
    m_session.overridePartyCount(options.partyCount);
    m_session.bindDevice(device);
    m_session.bindWorld(world);

    if ((!world.built() || world.isTower()) && !world.load(device, services.unpackedRoot)) {
        return false;
    }
    if (!m_hudLayer.load(device, services)) {
        return false;
    }
    m_party.loadClasses(services.unpackedRoot / kClassDataDirectory);
    m_audio.open(services.unpackedRoot, services.sounds, world.audio(),
                 world.ref().name.empty() ? 'L' : world.ref().name.front(),
                 world.level() != nullptr && world.level()->bossType >= 0);
    m_dialogue.loadMessages(device, m_staticTextures);
    if (auto* imported = world.imported()) {
        m_audio.bindAnnouncements([imported](auto lines, auto subject) {
            return imported->gameplayAnnouncement(lines, subject);
        });
    }
    m_hudLayer.loadNames(device, m_staticTextures);
    m_combat.loadWeapons();
    m_rendering.loadSkins(device, world.powerups(), m_combat.weapons());
    m_hudLayer.bindIndicators(device, world);
    const auto effectTextures = m_combat.bindTextures(world, m_staticTextures);
    m_hudLayer.bindArt(device, m_staticTextures);
    m_dialogue.loadGuide(device, m_staticTextures, world);
    bindLevel(device, world, services, party);
    m_party.spawnParty(party, options);
    m_hudLayer.greetParty(world.ref().isSecret());
    const s32 partySize = m_session.partyCount(static_cast<s32>(m_party.size()));
    m_travel.transporters.bind(device, world.layout(), world.itemScope(), partySize,
                               &world.collision());
    for (const DroppedItem& item : options.items) {
        world.placeItem(device, item.name, item.position);
    }
    world.setPlayerCount(partySize);
    m_hudLayer.beginRunes(device, world, partySize, party, m_staticTextures);
    m_loot.beginChallenge();
    if (world.ref().isSecret() &&
        m_session.challenge().state() == SecretChallenge::State::Inactive) {
        close();
        return false;
    }
    m_combat.prepareArena(device, world, services, partySize);
    m_session.levels().clear();
    for (const PlayerRuntime& runtime : m_party.members()) {
        const PlayerActor& actor = runtime.actor;
        m_session.levels().observe(actor.player(), experienceLevel(actor.save().experience()));
    }
    world.startTriggers(m_triggers.visitors(), &m_session.towerAccess());
    m_audio.bindAmbience(world.layout(), &world.scene());
    loadFigures(device, world);
    m_output.offerSoundtracks();
    m_output.settleSoundtrack(true);
    m_audio.startMusic(services.assets,
                       world.level() != nullptr ? world.level()->musicVolume : 1.0f);

    m_session.beginWelcome(options, party);
    const WorldLocator* arrival =
        world.arrivalPoint(options.arrivalWorld, &m_session.towerAccess());
    beginSpawn(device, options.position.has_value()
                           ? std::nullopt
                           : world.entranceCamera(arrival != nullptr ? arrival->next : 0));
    m_combat.bindAttacks(device, world, services, effectTextures, m_staticTextures, m_output);
    m_session.markOpen();
    openCeremonies(world);
    log::info("Tower: {} in the party", m_party.size());
    log::info("Level {} ({}): {} exit portals", world.ref().name, world.ref().title,
              m_travel.portals.size());
    m_rendering.gatherLights();

    for (s32 seat = 0; seat < PlaySessionContext::kPlayerCount; ++seat) {
        m_combat.setCheats(seat, options.consoleCheats[static_cast<usize>(seat)]);
    }

    m_hudLayer.openStyle();
    return true;
}

void PlayStageFacade::close() {
    m_session.invalidateSnapshots();
    m_rendering.select(std::nullopt);
    m_rewind.clear();
    m_session.disconnect();
    m_cameras.clearPresentation();
    m_session.clearChallenge();
    m_hudLayer.clearChallenge();
    m_output.endRecordedAudio();
    m_audio.stopCues();
    m_dialogue.clearVisit();
    m_console.clearObjects();
    m_session.clearConsole();
    m_console.releaseArchives();
    m_travel.ceremonies.clearCeremonies();
    m_dialogue.clearMessages();
    if (m_session.world() != nullptr) {
        m_session.world()->setPlayerCount(0);
    }
    m_dialogue.clearFigure();
    m_travel.portals.clear();
    m_travel.transporters.clear();
    m_session.switchCutscene().clear();
    m_combat.clearFixtures();
    m_travel.transition.release();
    m_travel.departure.clear();
    m_rendering.clearFigures();
    m_hudLayer.clearCompass();
    m_session.resetDeparture();
    m_combat.close();
    m_session.clearClocks();
    m_hudLayer.close();
    m_session.resetSeats();
    m_staticTextures.releaseTextures();
    m_session.clearWelcome();
    m_audio.close();
    m_travel.ceremonies.releaseFigures();
    m_party.clear();
    m_travel.arrival.clear();
    m_combat.releaseWeapons();
    m_session.close();
}

void PlayStageFacade::beginSpawn(RenderDevice& device, const std::optional<WorldCamera>& marker) {
    if (!m_combat.weapons().loaded()) {
        m_combat.loadWeapons();
    }
    std::vector<Vec3> positions;
    positions.reserve(m_party.size());
    std::vector<PlayerActor*> standing;
    std::optional<Vec3> low;
    Vec3 high{0};
    for (PlayerRuntime& runtime : m_party.simulation()) {
        positions.push_back(runtime.actor.position());
        const Vec3 follow = runtime.actor.followPoint();
        high = low ? glm::max(high, follow) : follow;
        low = low ? glm::min(*low, follow) : follow;
        if (!runtime.departed && runtime.life == PlayerLife::Standing && !runtime.ghost) {
            standing.push_back(&runtime.actor);
        }
    }
    auto* imported = m_session.world()->imported();
    const bool placed = imported != nullptr && imported->placeOpeningParty(standing);
    const std::span<const Vec3> materialising =
        placed ? std::span<const Vec3>{} : std::span<const Vec3>{positions};
    m_travel.arrival.begin(device, m_combat.weapons(), materialising, marker,
                           m_cameras.bossCameraOn() ? StartCamera::Mode::Legacy
                                                    : StartCamera::Mode::Standard,
                           low ? std::optional<Vec3>{(*low + high) * 0.5f} : std::nullopt);
    if (!positions.empty() && !placed) {
        m_audio.playEntrance();
    }
}

void PlayStageFacade::loadFigures(RenderDevice& device, LevelWorld& world) {
    const auto subjects = m_party.loadFigures(device, world, m_combat.weapons());
    m_cameras.frameParty(subjects, world);
}

void PlayStageFacade::openCeremonies(LevelWorld& world) {
    if (world.isTower()) {
        m_travel.ceremonies.open(m_travel.ceremonyScene(), m_hudLayer.hud().strings(),
                                 m_dialogue.strings(), m_travel.portals, m_session.levelBeaten());
    } else if (const auto* imported = world.imported(); imported != nullptr && !m_party.empty()) {
        Vec3 centre{0};
        for (const auto& runtime : m_party.members()) {
            centre += runtime.actor.position();
        }
        centre /= static_cast<f32>(m_party.size());
        if (const auto stage = imported->promotionStage(centre, world.collision())) {
            m_travel.ceremonies.openImported(m_travel.ceremonyScene(), m_hudLayer.hud().strings(),
                                             *stage);
        }
    }
}

void PlayStageFacade::bindLevel(RenderDevice& device, LevelWorld& world,
                                const GameServices& services, std::span<const PartyMember> party) {
    m_session.openAccess(party);
    if (services.levels != nullptr) {
        m_travel.portals.bind(device, world.layout(), world.itemScope(), *services.levels,
                              &world.collision(),
                              world.isTower() ? &m_session.towerAccess() : nullptr);
        for (const ExitPortals::ShutGate& gate : m_travel.portals.shutGates()) {
            world.shutPortalGlow(gate.world, gate.gate);
        }
    }
    m_combat.bindFixtures(device, world, services);
    m_session.refusePortal(-1);
    m_session.resetDeparture();

    m_travel.transition.load(device, services.unpackedRoot);

    for (usize i = 0; i < world.layout().objects().size(); ++i) {
        if (world.layout().objects()[i].name == kTempleLight) {
            world.setObjectAlpha(i, 0.0f);
        }
    }
}
}
