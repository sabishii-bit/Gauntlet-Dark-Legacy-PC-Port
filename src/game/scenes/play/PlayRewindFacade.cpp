#include "game/scenes/play/PlayRewindFacade.h"

#include <algorithm>
#include <chrono>
#include <format>

#include "engine/core/Types.h"
#include "engine/io/LocalRoster.h"

namespace gdl::game {
struct PlayMemento::Data {
    const PlayRewindFacade* owner = nullptr;
    const LevelWorld* worldOwner = nullptr;
    u64 generation = 0;
    PlayControlState state;
    struct Participant {
        PlayerSimulation simulation;
        PlayerRuntime::Presentation previous;
        PlayerFigure* figure = nullptr;
        PlayerFigure::LocalSnapshot figureState;
        std::optional<MikeyFigure> mikey;
        BodyGlow glow;
        WeaponGlow weaponGlow;
        u32 deathHeldEffect = 0;
    };
    std::vector<Participant> players;
    LevelWorld::LocalSnapshot world;
    LevelFixtures::LocalSnapshot fixtures;
    SpawnedObjects::LocalSnapshot spawned;
    LevelOpponents::LocalSnapshot opponents;
    PlayerAttacks::LocalSnapshot attacks;
    PlayerArsenal::LocalSnapshot arsenal;
    EffectTrees::LocalSnapshot effects;
    ExitPortals::LocalSnapshot portals;
    LevelTransporters::LocalSnapshot transporters;
    PortalDeparture::LocalSnapshot departure;
    LevelArrivalPresentation::LocalSnapshot arrival;
    SumnerFigure::LocalSnapshot sumner;
    PartyHud::LocalSnapshot hud;
    LevelMessages::LocalSnapshot messages;
    SumnerVisit::LocalSnapshot sumnerVisit;
    TowerPromotion::LocalSnapshot promotion;
    TowerRelics::LocalSnapshot relics;
    BossSequence::LocalSnapshot bossSequence;
    LevelSoundscape::LocalSnapshot audio;
    ChallengeHud::LocalSnapshot challengeHud;
    MechanicsFacade::LocalSnapshot mechanics;
    TowerCamera::State camera;
    TransitionScreen::State transition;
    SpeechTiming relicSpeech;
    SpeechTiming promotionSpeech;
    SoundCueToken relicCue;
    SoundCueToken promotionCue;
    std::optional<WorldCamera> previousCamera;
    SeatCameras::States seatCameras{};
    std::optional<WorldCamera> previousSeatView;
    bool previousBossCamera = false;
    bool namesHeld = false;
};

PlayMemento::PlayMemento() = default;
PlayMemento::~PlayMemento() = default;
PlayMemento::PlayMemento(PlayMemento&&) noexcept = default;
PlayMemento& PlayMemento::operator=(PlayMemento&&) noexcept = default;

const auto& PlayRewindFacade::sceneOwners() {
    using Data = LocalSnapshot::Data;

    static constexpr auto kOwners = local::parts(
        local::sample("world",
                      local::child([](auto& scene) -> auto& { return *scene.m_session.world; },
                                   &Data::world)),
        local::sample("fixtures",
                      local::child([](auto& scene) -> auto& { return scene.m_combat.fixtures; },
                                   &Data::fixtures)),
        local::sample("console-objects",
                      local::child([](auto& scene) -> auto& { return scene.m_console.spawned; },
                                   &Data::spawned)),
        local::sample("opponents",
                      local::child([](auto& scene) -> auto& { return scene.m_combat.opponents; },
                                   &Data::opponents)),
        local::sample("attacks",
                      local::child([](auto& scene) -> auto& { return scene.m_combat.attacks; },
                                   &Data::attacks)),
        local::sample("arsenal",
                      local::child([](auto& scene) -> auto& { return scene.m_combat.arsenal; },
                                   &Data::arsenal)),
        local::sample("effects",
                      local::child([](auto& scene) -> auto& { return scene.m_combat.effects; },
                                   &Data::effects)),
        local::sample("portals",
                      local::child([](auto& scene) -> auto& { return scene.m_travel.portals; },
                                   &Data::portals)),
        local::sample("transporters",
                      local::child([](auto& scene) -> auto& { return scene.m_travel.transporters; },
                                   &Data::transporters)),
        local::sample("departure",
                      local::child([](auto& scene) -> auto& { return scene.m_travel.departure; },
                                   &Data::departure)),
        local::sample("arrival",
                      local::child([](auto& scene) -> auto& { return scene.m_travel.arrival; },
                                   &Data::arrival)),
        local::sample("sumner",
                      local::child([](auto& scene) -> auto& { return scene.m_dialogue.sumner; },
                                   &Data::sumner)),
        local::sample("hud", local::child([](auto& scene) -> auto& { return scene.m_hudLayer.hud; },
                                          &Data::hud)),
        local::sample("messages",
                      local::child([](auto& scene) -> auto& { return scene.m_dialogue.messages; },
                                   &Data::messages)),
        local::sample(
            "sumner-visit",
            local::child([](auto& scene) -> auto& { return scene.m_dialogue.sumnerVisit; },
                         &Data::sumnerVisit)),
        local::sample(
            "promotion",
            local::child([](auto& scene) -> auto& { return scene.m_travel.ceremonies.promotion(); },
                         &Data::promotion)),
        local::sample(
            "relics",
            local::child([](auto& scene) -> auto& { return scene.m_travel.ceremonies.relics(); },
                         &Data::relics)),
        local::sample("boss-sequence",
                      local::child([](auto& scene) -> auto& { return scene.m_combat.bossSequence; },
                                   &Data::bossSequence)),
        local::sample("audio", local::child([](auto& scene) -> auto& { return scene.m_audio; },
                                            &Data::audio)),
        local::sample(
            "challenge-hud",
            local::child([](auto& scene) -> auto& { return scene.m_hudLayer.challengeHud; },
                         &Data::challengeHud)),
        local::sample("mechanics",
                      local::child([](auto& scene) -> auto& { return scene.m_combat.mechanics; },
                                   &Data::mechanics)));
    return kOwners;
}

std::optional<NativeStateDigest::Digest>
PlayRewindFacade::nativeLocalDigest(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved) || !registerNativeDigestResources()) {
        return std::nullopt;
    }
    for (const auto& player : saved.m_data->players) {
        if (player.mikey && !player.mikey->registerNativeResources(m_nativeDigestResources)) {
            return std::nullopt;
        }
    }
    NativeStateDigest digest{m_nativeDigestResources.resources()};
    if (!appendSceneDigest(digest, &saved)) {
        return std::nullopt;
    }
    return digest.checkedFinish();
}

bool PlayRewindFacade::appendSceneDigest(NativeStateDigest& digest, const LocalSnapshot* saved,
                                         NativeDigestProfile* profile) const {
    const auto measured = [&](std::string_view name, const auto& append) {
        if (!profile) {
            return append();
        }
        const auto began = std::chrono::steady_clock::now();
        const bool valid = append();
        const auto ended = std::chrono::steady_clock::now();

        profile->samples.push_back({name,
                                    std::chrono::duration<f64, std::micro>(ended - began).count(),
                                    valid ? digest.checkedFinish() : std::nullopt});
        return valid;
    };
    const auto* data = saved != nullptr ? saved->m_data.get() : nullptr;
    if (data) {
        [[maybe_unused]] const auto& [owner, worldOwner, generation, state, players, world,
                                      fixtures, spawned, opponents, attacks, arsenal, effects,
                                      portals, transporters, departure, arrival, sumner, hud,
                                      messages, sumnerVisit, promotion, relics, bossSequence, audio,
                                      challengeHud, mechanics, camera, transition, relicSpeech,
                                      promotionSpeech, relicCue, promotionCue, previousCamera,
                                      seatCameras, previousSeatView, previousBossCamera,
                                      namesHeld] = *data;
    }
    measured("control", [&] {
        digest.string("PlayScene.native.11");
        digest.value(m_session.world->ref());
        digest.value(m_session.simulationTickRate());
        digest.value(data ? data->state : m_session.sim);
        return digest.good();
    });
    if (!measured("players", [&] {
            digest.wide(m_party.players.size());
            for (usize i = 0; i < m_party.players.size(); ++i) {
                const auto& live = m_party.players[i];
                if (data) {
                    const auto& [simulation, previous, figure, figureState, mikey, glow, weaponGlow,
                                 deathHeldEffect] = data->players[i];
                    digest.values(simulation, previous);
                    digest.flag(figure != nullptr);
                    if (figure && !figure->appendLocalDigest(digest, figureState)) {
                        return false;
                    }
                    digest.values(mikey, glow, weaponGlow, deathHeldEffect);
                } else {
                    digest.values(live.simulation(), live.previous);
                    digest.flag(live.figure != nullptr);
                    if (live.figure && !live.figure->appendNativeDigest(digest)) {
                        return false;
                    }
                    digest.flag(live.mikeyFigure != nullptr);
                    if (live.mikeyFigure) {
                        digest.value(*live.mikeyFigure);
                    }
                    digest.values(live.glow, live.weaponGlow, live.deathHeldEffect);
                }
            }
            return digest.good();
        })) {
        return false;
    }

    const auto child = [&](std::string_view name, const auto& part) {
        const bool valid = measured(name, [&] {
            return local::append(*this, local::parts(part), digest, data, local::noValues());
        });
        if (!valid) {
            digest.invalidate();
        }
    };
    local::eachSample(sceneOwners(), child);
    measured("camera-speech", [&] {
        digest.values(data ? data->camera : m_cameras.follow.localState(),
                      data ? data->transition : m_travel.transition.state(),
                      data ? data->relicSpeech : m_travel.ceremonies.relicVoice().timing,
                      data ? data->promotionSpeech : m_travel.ceremonies.promotionVoice().timing,
                      data ? data->relicCue : m_travel.ceremonies.relicVoice().cue,
                      data ? data->promotionCue : m_travel.ceremonies.promotionVoice().cue,
                      data ? data->previousCamera : m_cameras.previousCamera,
                      data ? data->seatCameras : m_cameras.seatCameraStates(),
                      data ? data->previousBossCamera : m_cameras.previousBossCamera,
                      data ? data->namesHeld : m_hudLayer.names.held());
        return digest.good();
    });
    return digest.good();
}

bool PlayRewindFacade::saveLocal(LocalSnapshot& saved) const {
    if (!m_session.open || m_session.world == nullptr) {
        saved.m_data.reset();
        return false;
    }
    if (!saved.m_data) {
        saved.m_data = std::make_unique<LocalSnapshot::Data>();
    }
    auto& data = *saved.m_data;
    data.owner = nullptr;
    data.worldOwner = m_session.world;
    data.generation = m_session.openGeneration;
    data.state = m_session.sim;
    data.players.resize(m_party.players.size());
    for (usize i = 0; i < m_party.players.size(); ++i) {
        const auto& live = m_party.players[i];
        auto& player = data.players[i];
        player.simulation = live.simulation();
        player.previous = live.previous;
        player.figure = live.figure.get();
        if (live.figure != nullptr) {
            live.figure->saveLocal(player.figureState);
        }
        if (live.mikeyFigure != nullptr) {
            player.mikey = *live.mikeyFigure;
        } else {
            player.mikey.reset();
        }
        player.glow = live.glow;
        player.weaponGlow = live.weaponGlow;
        player.deathHeldEffect = live.deathHeldEffect;
    }

    if (!local::save(*this, sceneOwners(), data, local::noValues())) {
        data.owner = nullptr;
        return false;
    }
    m_travel.ceremonies.saveVoices(data.relicSpeech, data.promotionSpeech, data.relicCue,
                                   data.promotionCue);
    data.camera = m_cameras.follow.localState();
    data.transition = m_travel.transition.state();
    data.previousCamera = m_cameras.previousCamera;
    data.seatCameras = m_cameras.seatCameraStates();
    data.previousSeatView = m_cameras.previousSeatView;
    data.previousBossCamera = m_cameras.previousBossCamera;
    data.namesHeld = m_hudLayer.names.held();
    data.owner = this;
    return true;
}

bool PlayRewindFacade::canRestoreLocal(const LocalSnapshot& saved) const {
    if (!m_session.open || !saved.m_data || saved.m_data->owner != this ||
        saved.m_data->worldOwner != m_session.world ||
        saved.m_data->generation != m_session.openGeneration ||
        saved.m_data->players.size() != m_party.players.size()) {
        return false;
    }
    const auto& data = *saved.m_data;
    for (usize i = 0; i < m_party.players.size(); ++i) {
        const auto& player = data.players[i];

        if (player.simulation.actor.player() != m_party.players[i].actor.player() ||
            !m_travel.ceremonies.ownsFigure(m_party.players, i, player.figure) ||
            (player.figure != nullptr && !player.figure->canRestoreLocal(player.figureState))) {
            return false;
        }
    }
    return local::admits(*this, sceneOwners(), data, local::noValues());
}

bool PlayRewindFacade::matchesLocalControl(const LocalSnapshot& saved) const {
    return m_session.open && m_session.world != nullptr && saved.m_data &&
           saved.m_data->owner == this && saved.m_data->worldOwner == m_session.world &&
           saved.m_data->generation == m_session.openGeneration &&
           m_session.sim == saved.m_data->state;
}

bool PlayRewindFacade::restoreLocal(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    const auto& data = *saved.m_data;
    local::restore(*this, sceneOwners(), data, local::noValues());
    m_travel.ceremonies.restoreVoices(data.relicSpeech, data.promotionSpeech, data.relicCue,
                                      data.promotionCue);
    m_session.sim = data.state;
    for (usize i = 0; i < m_party.players.size(); ++i) {
        const auto& player = data.players[i];
        auto& live = m_party.players[i];
        m_travel.ceremonies.activateFigure(m_party.players, i, player.figure);
        live.simulation() = player.simulation;
        live.previous = player.previous;
        if (live.figure != nullptr) {
            live.figure->restoreLocal(player.figureState);
        }
        if (player.mikey) {
            if (!live.mikeyFigure) {
                live.mikeyFigure = std::make_unique<MikeyFigure>(*player.mikey);
            } else {
                *live.mikeyFigure = *player.mikey;
            }
        } else {
            live.mikeyFigure.reset();
        }
        live.glow = player.glow;
        live.weaponGlow = player.weaponGlow;
        live.deathHeldEffect = player.deathHeldEffect;

        live.ghost = m_session.cheats(live.actor.player()).noclip;
    }
    m_cameras.follow.restoreLocal(data.camera);
    m_travel.transition.restoreLocal(data.transition);
    m_cameras.previousCamera = data.previousCamera;
    m_cameras.seats.restore(data.seatCameras);
    m_cameras.previousSeatView = data.previousSeatView;
    m_cameras.previousBossCamera = data.previousBossCamera;
    m_hudLayer.names.restoreHeld(data.namesHeld);
    return true;
}

bool PlayRewindFacade::nativePresentationReady() const {
    if (!m_session.open || m_session.world == nullptr || !m_dialogue.messages.nativeReady() ||
        (m_session.world->isTower() &&
         !m_dialogue.sumnerVisit.nativeReady(m_dialogue.messages.text()))) {
        return false;
    }

    return std::ranges::all_of(m_party.players, [](const auto& player) {
        return player.departed || (player.figure != nullptr && player.figure->animator().bound());
    });
}

bool PlayRewindFacade::registerNativeDigestResources() {
    auto& resources = m_nativeDigestResources;
    if (!resources.good() || m_session.world == nullptr || m_session.device == nullptr ||
        !resources.registerBuiltinTexture(m_session.device->whiteTexture(), "opaque-white")) {
        return false;
    }
    const auto archive = [&](const ItemArchive& source, std::string_view key) {
        return !source.loaded() || resources.registerArchive(source, key);
    };
    const auto stage = std::format("stage/{}", m_session.world->ref().name);
    usize slot = 0;
    for (const auto* source : m_session.world->itemScope().archives()) {
        if (!archive(*source, std::format("{}/items/{}", stage, slot++))) {
            return false;
        }
    }
    if (!archive(m_session.world->powerups(), "powerups") ||
        !archive(m_combat.weapons, "weapons") ||
        !resources.registerTextures(m_staticTextures, "static") ||
        (!m_session.world->realmItems().loaded() &&
         !resources.registerTextures(m_session.world->realmItems().textures,
                                     stage + "/empty-realm")) ||
        !resources.registerTextures(m_session.world->textures(), stage + "/textures") ||
        !resources.registerCollision(m_session.world->collision(), stage) ||
        !resources.registerLayout(m_session.world->layout(), stage) ||
        !resources.registerHazards(m_session.world->hazards(), stage)) {
        return false;
    }
    if (!m_combat.opponents.enemies().registerNativeResources(resources, stage + "/swarm")) {
        return false;
    }
    for (auto& [name, items] : m_console.borrowedItems) {
        usize lender = 0;
        for (const auto* source : items->scope().archives()) {
            if (!archive(*source, std::format("console/{}/items/{}", name, lender++))) {
                return false;
            }
        }
    }
    for (const auto& player : m_party.players) {
        if (player.figure && !player.figure->registerNativeResources(resources)) {
            return false;
        }
        if (player.mikeyFigure && !player.mikeyFigure->registerNativeResources(resources)) {
            return false;
        }
    }
    if (!m_travel.ceremonies.registerRetainedFigures(resources)) {
        return false;
    }
    return m_combat.opponents.critters().registerNativeResources(resources, stage + "/critters") &&
           m_combat.opponents.bosses().registerNativeResources(resources, stage + "/bosses") &&
           m_combat.opponents.generators().registerNativeResources(resources) &&
           m_combat.opponents.statues().registerNativeResources(resources) &&
           m_session.world->registerNativeResources(resources) &&
           m_combat.fixtures.registerNativeResources(resources) &&
           m_combat.arsenal.registerNativeResources(resources) &&
           m_travel.portals.registerNativeResources(resources) &&
           m_travel.ceremonies.relics().registerNativeResources(resources) &&
           m_combat.effects.registerNativeResources(resources) && resources.good();
}

std::optional<NativeStateDigest::Digest>
PlayRewindFacade::nativeAgreementDigest(NativeDigestProfile* profile) {
    if (profile) {
        profile->samples.clear();
    }
    if (!m_session.open || m_session.world == nullptr) {
        return std::nullopt;
    }
    bool registered = false;
    if (profile) {
        const auto began = std::chrono::steady_clock::now();
        registered = registerNativeDigestResources();
        profile->samples.push_back(
            {"resources",
             std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - began)
                 .count(),
             std::nullopt});
    } else {
        registered = registerNativeDigestResources();
    }
    if (!registered) {
        return std::nullopt;
    }
    NativeStateDigest digest{m_nativeDigestResources.resources()};
    if (profile) {
        profile->samples.back().runningDigest = digest.checkedFinish();
    }
    if (!appendSceneDigest(digest, nullptr, profile)) {
        return std::nullopt;
    }
    return digest.checkedFinish();
}
}
