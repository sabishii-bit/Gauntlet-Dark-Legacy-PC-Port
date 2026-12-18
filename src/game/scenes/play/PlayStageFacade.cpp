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
    m_travel.bindTransporters(device, world, partySize);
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
    m_travel.beginSpawn(device,
                        options.position.has_value()
                            ? std::nullopt
                            : world.entranceCamera(arrival != nullptr ? arrival->next : 0),
                        m_cameras.bossCameraOn());
    m_combat.bindAttacks(device, world, services, effectTextures, m_staticTextures, m_output);
    m_session.markOpen();
    m_travel.openCeremonies(world, m_hudLayer.hud().strings());
    log::info("Tower: {} in the party", m_party.size());
    log::info("Level {} ({}): {} exit portals", world.ref().name, world.ref().title,
              m_travel.portals().size());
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
    m_travel.clearCeremonies();
    m_dialogue.clearMessages();
    if (m_session.world() != nullptr) {
        m_session.world()->setPlayerCount(0);
    }
    m_dialogue.clearFigure();
    m_travel.clearRoutes();
    m_session.switchCutscene().clear();
    m_combat.clearFixtures();
    m_travel.clearDeparture();
    m_rendering.clearFigures();
    m_hudLayer.clearCompass();
    m_session.resetDeparture();
    m_combat.close();
    m_session.clearClocks();
    m_hudLayer.close();
    m_session.resetSeats();
    m_shop.close();
    m_staticTextures.releaseTextures();
    m_session.clearWelcome();
    m_audio.close();
    m_travel.releaseFigures();
    m_party.clear();
    m_travel.clearArrival();
    m_combat.releaseWeapons();
    m_session.close();
}

void PlayStageFacade::loadFigures(RenderDevice& device, LevelWorld& world) {
    const auto subjects = m_party.loadFigures(device, world, m_combat.weapons());
    m_cameras.frameParty(subjects, world);
}

void PlayStageFacade::bindLevel(RenderDevice& device, LevelWorld& world,
                                const GameServices& services, std::span<const PartyMember> party) {
    m_session.openAccess(party);
    m_travel.bindPortals(device, world, services);
    m_combat.bindFixtures(device, world, services);
    m_session.refusePortal(-1);
    m_session.resetDeparture();

    m_travel.loadTransition(device);

    for (usize i = 0; i < world.layout().objects().size(); ++i) {
        if (world.layout().objects()[i].name == kTempleLight) {
            world.setObjectAlpha(i, 0.0f);
        }
    }
}
}
