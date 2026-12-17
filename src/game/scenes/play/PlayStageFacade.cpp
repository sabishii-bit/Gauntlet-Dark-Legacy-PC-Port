#include "game/scenes/play/PlayStageFacade.h"

#include <array>
#include <functional>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/characters/Progression.h"
#include "game/party/TargetAssist.h"

namespace gdl::game {
namespace {
constexpr std::string_view kWeaponsArchive = "WEAPONS";
constexpr std::string_view kTempleLight = "L1XPLIGHTRAY01";
constexpr std::string_view kClassDataDirectory = "pdata";
}

bool PlayStageFacade::open(RenderDevice& device, const GameServices& services, LevelWorld& world,
                           std::span<const PartyMember> party, const PlayOptions& options,
                           const PlaySceneLinks& links) {
    close();
    m_session.bindServices(services, links);
    m_combat.mechanics.open(services.mechanics, {.tower = world.isTower()});
    m_combat.syncMechanics();
    m_session.overridePartyCount(options.partyCount);
    m_session.bindDevice(device);
    m_session.bindWorld(world);

    if ((!world.built() || world.isTower()) && !world.load(device, services.unpackedRoot)) {
        return false;
    }
    if (!m_hudLayer.darkLegacyHud.load(device, services.unpackedRoot, services.strings)) {
        return false;
    }
    m_hudLayer.hud.load(services.unpackedRoot, services.strings);
    m_party.classes.load(services.unpackedRoot / kClassDataDirectory);
    m_audio.open(services.unpackedRoot, services.sounds, world.audio(),
                 world.ref().name.empty() ? 'L' : world.ref().name.front(),
                 world.level() != nullptr && world.level()->bossType >= 0);
    m_dialogue.messages.load(device, m_staticTextures, m_session.services().unpackedRoot,
                             m_session.services().strings);
    if (auto* imported = world.imported()) {
        imported->bindStrings(services.strings);
        m_dialogue.messages.setPresentation(imported->messagePresentation());
        m_audio.bindAnnouncements([imported](auto lines, auto subject) {
            return imported->gameplayAnnouncement(lines, subject);
        });
    }
    m_hudLayer.names.load(device, m_session.services().unpackedRoot, m_staticTextures);
    m_combat.weapons.load(services.unpackedRoot / kWeaponsArchive);
    m_rendering.figures.loadSkins(device, world.powerups(), m_combat.weapons);
    m_hudLayer.compass.bind(device, world.powerups());
    m_hudLayer.hud.bindHourglass(device, world.powerups(), links.stopTimeTotal);
    const std::array<TextureSet*, 5> effectTextures{
        &m_combat.weapons.textures, &world.items().textures, &world.realmItems().textures,
        &world.powerups().textures, &m_staticTextures};
    m_combat.effects.setTextureLenders(effectTextures);
    if (const auto glow = m_staticTextures.find("FONT32_GLOW")) {
        m_hudLayer.glowSheet = &m_staticTextures.texture(device, *glow);
        m_hudLayer.darkLegacyHud.setGlow(m_hudLayer.glowSheet);
    }
    m_hudLayer.darkLegacyHud.setHelpScroll(&m_staticTextures);

    if (world.isTower() || world.imported()) {
        m_dialogue.sumnerVisit.load(device, m_staticTextures, m_session.world()->powerups(),
                                    m_session.services().unpackedRoot,
                                    m_session.services().strings);
    }
    if (world.isTower()) {
        m_dialogue.sumner.load(device, world.items(), world.layout());
    }

    bindLevel(device, world, services, party);
    m_party.spawnParty(party, options);
    m_hudLayer.hud.stepHourglass(0, m_party.players);
    PartyNames::show(m_party.players);

    if (!world.ref().isSecret()) {
        m_hudLayer.hud.showRelics();
    }
    const s32 partySize = m_session.partyCount(static_cast<s32>(m_party.players.size()));
    m_travel.transporters.bind(device, world.layout(), world.itemScope(), partySize,
                               &world.collision());
    for (const DroppedItem& item : options.items) {
        world.placeItem(device, item.name, item.position);
    }
    world.setPlayerCount(partySize);
    beginRunes(device, world, partySize, party);
    m_loot.beginChallenge();
    if (world.ref().isSecret() &&
        m_session.challenge().state() == SecretChallenge::State::Inactive) {
        close();
        return false;
    }
    m_combat.prepareArena(device, world, services, partySize);
    m_session.levels().clear();
    for (const PlayerRuntime& runtime : m_party.players) {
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
    bindAttacks(device, world, services, effectTextures);
    m_session.markOpen();
    openCeremonies(world);
    log::info("Tower: {} in the party", m_party.players.size());
    log::info("Level {} ({}): {} exit portals", world.ref().name, world.ref().title,
              m_travel.portals.size());
    m_rendering.gatherLights();

    for (s32 seat = 0; seat < PlaySessionContext::kPlayerCount; ++seat) {
        m_combat.setCheats(seat, options.consoleCheats[static_cast<usize>(seat)]);
    }

    m_hudLayer.hudStyle.open(links.hudStyles, m_hudLayer.configuredHudStyle(), device,
                             m_hudLayer.darkLegacyHud, m_hudLayer.hudMembers());
    return true;
}

void PlayStageFacade::close() {
    m_session.invalidateSnapshots();
    m_rendering.picking.select(std::nullopt);
    m_rewind.clear();
    m_session.disconnect();
    m_cameras.clearPresentation();
    m_session.clearChallenge();
    m_hudLayer.challengeHud.clear();
    m_output.endRecordedAudio();
    m_audio.stopCues();
    m_dialogue.sumnerVisit.clear();
    m_dialogue.clearGateways();
    m_console.spawned.clear();
    m_session.clearConsole();
    m_console.borrowedItems.clear();
    m_travel.ceremonies.clearCeremonies();
    m_dialogue.messages.clear();
    if (m_session.world() != nullptr) {
        m_session.world()->setPlayerCount(0);
    }
    m_dialogue.sumner.clear();
    m_travel.portals.clear();
    m_travel.transporters.clear();
    m_session.switchCutscene().clear();
    m_combat.fixtures.clear();
    m_travel.transition.release();
    m_travel.departure.clear();
    m_rendering.figures.clear();
    m_hudLayer.compass.clear();
    m_session.resetDeparture();
    m_combat.attacks.clear();
    m_combat.arsenal.clear();
    m_combat.bossSequence.clear();
    m_combat.effects.clear();
    m_combat.mechanics.close();
    m_combat.opponents.close();
    m_session.clearClocks();
    m_hudLayer.hudStyle.close();
    m_hudLayer.darkLegacyHud.clear();
    m_hudLayer.hud.clear();
    m_hudLayer.names.clear();
    m_hudLayer.glowSheet = nullptr;
    m_session.resetSeats();
    m_staticTextures.releaseTextures();
    m_session.clearWelcome();
    m_audio.close();
    m_travel.ceremonies.releaseFigures();
    m_party.players.clear();
    m_travel.arrival.clear();
    m_combat.weapons.release();
    m_session.close();
}

void PlayStageFacade::beginSpawn(RenderDevice& device, const std::optional<WorldCamera>& marker) {
    if (!m_combat.weapons.loaded()) {
        m_combat.weapons.load(m_session.services().unpackedRoot / kWeaponsArchive);
    }
    std::vector<Vec3> positions;
    positions.reserve(m_party.players.size());
    std::vector<PlayerActor*> standing;
    std::optional<Vec3> low;
    Vec3 high{0};
    for (PlayerRuntime& runtime : m_party.players) {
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
    m_travel.arrival.begin(device, m_combat.weapons, materialising, marker,
                           m_cameras.bossCameraOn() ? StartCamera::Mode::Legacy
                                                    : StartCamera::Mode::Standard,
                           low ? std::optional<Vec3>{(*low + high) * 0.5f} : std::nullopt);
    if (!positions.empty() && !placed) {
        m_audio.playEntrance();
    }
}

void PlayStageFacade::beginRunes(RenderDevice& device, LevelWorld& world, s32 partySize,
                                 std::span<const PartyMember> party) {
    if (!world.isTower()) {
        const PlacedItems& items = world.placedItems();
        for (usize i = 0; i < items.size(); ++i) {
            const auto& item = items.item(i);
            if (item.subtype == ItemInfo::kRunestone && !item.taken && item.shownTo(partySize)) {
                m_session.trackRune(i);
                m_session.runeMeter().begin(item.value, item.position,
                                            world.layout().maxBounds() - world.layout().minBounds(),
                                            world.ref().realmId, party);
            }
        }
        if (m_session.runeMeter().visible()) {
            const Texture* frame = nullptr;
            const Texture* column = nullptr;
            if (const auto found = m_staticTextures.find("THERMBASE")) {
                frame = &m_staticTextures.texture(device, *found);
            }
            if (const auto found = m_staticTextures.find("THERMCOL")) {
                column = &m_staticTextures.texture(device, *found);
            }
            m_hudLayer.darkLegacyHud.setRuneMeter(frame, column);
        }
    }
}

void PlayStageFacade::loadFigures(RenderDevice& device, LevelWorld& world) {
    std::vector<CameraSubject> subjects;
    subjects.reserve(m_party.players.size());
    for (PlayerRuntime& runtime : m_party.players) {
        const auto size = world.imported() && !world.imported()->playerLevelGrowth()
                              ? PlayerFigure::LevelSize::LevelOne
                              : PlayerFigure::LevelSize::Progression;
        runtime.figure = PlayerFigure::load(device, m_session.services().unpackedRoot,
                                            runtime.actor.save(), Entrance::Play, size);
        if (runtime.figure != nullptr) {
            runtime.figure->setCompanionPowerups(device, world.powerups(),
                                                 runtime.actor.save().progress().inventory,
                                                 &m_combat.weapons);
        }
        subjects.push_back(CameraSubject{runtime.actor.position(), runtime.actor.followPoint(),
                                         runtime.actor.height() * 0.5f});
    }
    m_cameras.frameParty(subjects, world);
}

void PlayStageFacade::openCeremonies(LevelWorld& world) {
    if (world.isTower()) {
        m_travel.ceremonies.open(m_travel.ceremonyScene(), m_hudLayer.hud.strings(),
                                 m_dialogue.messages.strings(), m_travel.portals,
                                 m_session.levelBeaten());
    } else if (const auto* imported = world.imported();
               imported != nullptr && !m_party.players.empty()) {
        Vec3 centre{0};
        for (const auto& runtime : m_party.players) {
            centre += runtime.actor.position();
        }
        centre /= static_cast<f32>(m_party.players.size());
        if (const auto stage = imported->promotionStage(centre, world.collision())) {
            m_travel.ceremonies.openImported(m_travel.ceremonyScene(), m_hudLayer.hud.strings(),
                                             *stage);
        }
    }
}

void PlayStageFacade::bindAttacks(RenderDevice& device, LevelWorld& world,
                                  const GameServices& services,
                                  const std::array<TextureSet*, 5>& effectTextures) {
    std::function<bool(s32, f32, u32, s32)> strikeMuzzleObject;
    if (auto* imported = world.imported()) {
        strikeMuzzleObject = [imported](s32 object, f32 power, u32 flags, s32 player) {
            return imported->strikeWorldObject(object, power, flags, player);
        };
    }
    m_combat.arsenal.bind(
        {device, m_party.classes, m_combat.weapons, world.collision(), m_combat.effects, m_audio,
         services.sounds, world.wallHitSound(), world.isTower(),
         (world.level() != nullptr && world.level()->bossType >= 0) ||
             (world.imported() != nullptr && world.imported()->importedBoss() != nullptr),
         &world.powerups(),
         services.config != nullptr ? &services.config->multiplayer.mode : nullptr,
         std::move(strikeMuzzleObject)},
        effectTextures);
    m_combat.attacks.bind(
        {device, m_party.classes, world, m_combat.weapons, m_combat.effects, m_audio,
         services.sounds, m_combat.arsenal, m_session.dimmer(), &m_session.shake(),
         services.config != nullptr ? &services.config->multiplayer.mode : nullptr,
         services.config != nullptr && services.config->difficulty.level == "easy"
             ? TargetAssist::kEasyFacingDot
             : TargetAssist::kFacingDot,
         [this](s32 player) {
             m_output.emitOutput(
                 PlayOutputJournal::RumbleCommand{player, 0, ControlFeedback::ThunderHammer});
         }});
    m_combat.bossSequence.bind({device, world, m_combat.weapons, m_staticTextures, m_combat.effects,
                                m_audio, services.levels});
    m_combat.bossSequence.advanceLegend(0, m_combat.opponents.bosses(), m_party.players);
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
    m_combat.fixtures.bind(
        {device, world, m_combat.weapons, m_combat.effects, m_audio,
         services.config != nullptr ? services.config->difficulty.gain() : 1.0f});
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
