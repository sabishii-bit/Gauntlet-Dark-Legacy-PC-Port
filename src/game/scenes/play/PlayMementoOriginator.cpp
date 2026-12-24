#include "game/scenes/play/PlayMementoOriginator.h"

#include <chrono>
#include <format>
#include <memory>
#include <string_view>

#include "engine/assets/AssetScope.h"
#include "engine/core/Types.h"
#include "engine/io/LocalRoster.h"

namespace gdl::game {
struct PlayMemento::Data {
    const PlayMementoOriginator* owner = nullptr;
    const LevelWorld* worldOwner = nullptr;
    u64 generation = 0;
    PlayControlState state;
    PlayPartyFacade::HistoryRecord party;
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
    PlayCameraFacade::HistoryRecord camera;
    PlayTravelFacade::HistoryRecord travel;
    PlayHudFacade::HistoryRecord names;
};

PlayMemento::PlayMemento() = default;
PlayMemento::~PlayMemento() = default;
PlayMemento::PlayMemento(PlayMemento&&) noexcept = default;
PlayMemento& PlayMemento::operator=(PlayMemento&&) noexcept = default;

const auto& PlayMementoOriginator::sceneOwners() {
    using Data = LocalSnapshot::Data;

    static constexpr auto kOwners = local::parts(
        local::sample("world", local::child([](auto& scene) -> auto& { return *scene.m_world; },
                                            &Data::world)),
        local::sample("fixtures",
                      local::child([](auto& scene) { return scene.m_combat.fixturesHistory(); },
                                   &Data::fixtures)),
        local::sample("console-objects",
                      local::child([](auto& scene) { return scene.m_console.spawnedHistory(); },
                                   &Data::spawned)),
        local::sample("opponents",
                      local::child([](auto& scene) { return scene.m_combat.opponentsHistory(); },
                                   &Data::opponents)),
        local::sample("attacks",
                      local::child([](auto& scene) { return scene.m_combat.attacksHistory(); },
                                   &Data::attacks)),
        local::sample("arsenal",
                      local::child([](auto& scene) { return scene.m_combat.arsenalHistory(); },
                                   &Data::arsenal)),
        local::sample("effects",
                      local::child([](auto& scene) { return scene.m_combat.effectsHistory(); },
                                   &Data::effects)),
        local::sample("portals",
                      local::child([](auto& scene) { return scene.m_travel.portalsHistory(); },
                                   &Data::portals)),
        local::sample("transporters",
                      local::child([](auto& scene) { return scene.m_travel.transportersHistory(); },
                                   &Data::transporters)),
        local::sample("departure",
                      local::child([](auto& scene) { return scene.m_travel.departureHistory(); },
                                   &Data::departure)),
        local::sample("arrival",
                      local::child([](auto& scene) { return scene.m_travel.arrivalHistory(); },
                                   &Data::arrival)),
        local::sample("sumner",
                      local::child([](auto& scene) { return scene.m_dialogue.sumnerHistory(); },
                                   &Data::sumner)),
        local::sample("hud", local::child([](auto& scene) { return scene.m_hudLayer.hudHistory(); },
                                          &Data::hud)),
        local::sample("messages",
                      local::child([](auto& scene) { return scene.m_dialogue.messagesHistory(); },
                                   &Data::messages)),
        local::sample(
            "sumner-visit",
            local::child([](auto& scene) { return scene.m_dialogue.sumnerVisitHistory(); },
                         &Data::sumnerVisit)),
        local::sample("promotion",
                      local::child([](auto& scene) { return scene.m_travel.promotionHistory(); },
                                   &Data::promotion)),
        local::sample("relics",
                      local::child([](auto& scene) { return scene.m_travel.relicsHistory(); },
                                   &Data::relics)),
        local::sample("boss-sequence",
                      local::child([](auto& scene) { return scene.m_combat.bossSequenceHistory(); },
                                   &Data::bossSequence)),
        local::sample("audio", local::child([](auto& scene) -> auto& { return scene.m_audio; },
                                            &Data::audio)),
        local::sample(
            "challenge-hud",
            local::child([](auto& scene) { return scene.m_hudLayer.challengeHudHistory(); },
                         &Data::challengeHud)),
        local::sample("mechanics",
                      local::child([](auto& scene) { return scene.m_combat.mechanicsHistory(); },
                                   &Data::mechanics)));
    return kOwners;
}

std::optional<NativeStateDigest::Digest>
PlayMementoOriginator::nativeLocalDigest(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved) || !registerNativeDigestResources()) {
        return std::nullopt;
    }
    if (!PlayPartyFacade::registerSnapshot(saved.m_data->party, m_nativeDigestResources)) {
        return std::nullopt;
    }
    NativeStateDigest digest{m_nativeDigestResources.resources()};
    if (!appendSceneDigest(digest, &saved)) {
        return std::nullopt;
    }
    return digest.checkedFinish();
}

bool PlayMementoOriginator::appendSceneDigest(NativeStateDigest& digest, const LocalSnapshot* saved,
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
        [[maybe_unused]] const auto& [owner, worldOwner, generation, state, party, world, fixtures,
                                      spawned, opponents, attacks, arsenal, effects, portals,
                                      transporters, departure, arrival, sumner, hud, messages,
                                      sumnerVisit, promotion, relics, bossSequence, audio,
                                      challengeHud, mechanics, camera, travel, names] = *data;
    }
    measured("control", [&] {
        digest.string("PlayScene.native.12");
        digest.value(m_world->ref());
        digest.value(m_level.simulationTickRate());
        if (data) {
            digest.value(data->state);
        } else {
            PlayControlState state;
            saveControl(state);
            digest.value(state);
        }
        return digest.good();
    });
    if (!measured("players",
                  [&] { return m_party.appendDigest(digest, data ? &data->party : nullptr); })) {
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
        const auto view = data ? data->camera : m_cameras.saveView();
        const auto travel = data ? data->travel : m_travel.saveTravel();
        const auto names = data ? data->names : m_hudLayer.saveNames();
        view.appendFollow(digest);
        travel.appendDigest(digest);
        view.appendPresentation(digest);
        names.appendDigest(digest);
        return digest.good();
    });
    return digest.good();
}

bool PlayMementoOriginator::saveLocal(LocalSnapshot& saved) const {
    if (!m_level.isOpen() || m_world == nullptr) {
        saved.m_data.reset();
        return false;
    }
    if (!saved.m_data) {
        saved.m_data = std::make_unique<LocalSnapshot::Data>();
    }
    auto& data = *saved.m_data;
    data.owner = nullptr;
    data.worldOwner = m_world;
    data.generation = m_level.generation();
    saveControl(data.state);
    m_party.saveLocal(data.party);
    if (!local::save(*this, sceneOwners(), data, local::noValues())) {
        data.owner = nullptr;
        return false;
    }
    data.travel = m_travel.saveTravel();
    data.camera = m_cameras.saveView();
    data.names = m_hudLayer.saveNames();
    data.owner = this;
    return true;
}

bool PlayMementoOriginator::canRestoreLocal(const LocalSnapshot& saved) const {
    if (!m_level.isOpen() || !saved.m_data || saved.m_data->owner != this ||
        saved.m_data->worldOwner != m_world || saved.m_data->generation != m_level.generation()) {
        return false;
    }
    const auto& data = *saved.m_data;
    if (!m_travel.admitsParty(data.party)) {
        return false;
    }
    return local::admits(*this, sceneOwners(), data, local::noValues());
}

bool PlayMementoOriginator::matchesLocalControl(const LocalSnapshot& saved) const {
    if (!m_level.isOpen() || m_world == nullptr || !saved.m_data || saved.m_data->owner != this ||
        saved.m_data->worldOwner != m_world || saved.m_data->generation != m_level.generation()) {
        return false;
    }
    PlayControlState current;
    saveControl(current);
    return current == saved.m_data->state &&
           m_travel.campaignExit() == saved.m_data->travel.campaignExit;
}

bool PlayMementoOriginator::restoreLocal(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    const auto& data = *saved.m_data;
    local::restore(*this, sceneOwners(), data, local::noValues());
    m_travel.restoreSpeech(data.travel);
    restoreControl(data.state);
    m_travel.restoreParty(data.party);
    m_cameras.restoreView(data.camera);
    m_travel.restoreTransition(data.travel);
    m_hudLayer.restoreNames(data.names);
    return true;
}

bool PlayMementoOriginator::nativePresentationReady() const {
    if (!m_level.isOpen() || m_world == nullptr || !m_dialogue.nativeReady()) {
        return false;
    }

    return m_party.presentationReady();
}

bool PlayMementoOriginator::registerNativeDigestResources() {
    auto& resources = m_nativeDigestResources;
    if (!resources.good() || m_world == nullptr || m_device == nullptr ||
        !resources.registerBuiltinTexture(m_device->whiteTexture(), "opaque-white")) {
        return false;
    }
    const auto archive = [&](const ItemArchive& source, std::string_view key) {
        return !source.loaded() || resources.registerArchive(source, key);
    };
    const auto stage = std::format("stage/{}", m_world->ref().name);
    usize slot = 0;
    const AssetScope scope = m_world->itemScope();
    for (const auto* source : scope.archives()) {
        if (!archive(*source, std::format("{}/items/{}", stage, slot++))) {
            return false;
        }
    }
    if (!archive(m_world->powerups(), "powerups") || !archive(m_combat.weapons(), "weapons") ||
        !resources.registerTextures(m_staticTextures, "static") ||
        (!m_world->items().loaded() &&
         !resources.registerTextures(m_world->items().textures, stage + "/empty-items")) ||
        (!m_world->realmItems().loaded() &&
         !resources.registerTextures(m_world->realmItems().textures, stage + "/empty-realm")) ||
        !resources.registerTextures(m_world->textures(), stage + "/textures") ||
        !resources.registerCollision(m_world->collision(), stage) ||
        !resources.registerLayout(m_world->layout(), stage) ||
        !resources.registerHazards(m_world->hazards(), stage)) {
        return false;
    }
    if (!m_combat.opponents().enemies().registerNativeResources(resources, stage + "/swarm")) {
        return false;
    }
    if (!m_console.registerArchives(archive)) {
        return false;
    }
    if (!m_party.registerFigures(resources)) {
        return false;
    }
    if (!m_travel.registerFigures(resources)) {
        return false;
    }
    return m_combat.registerOpponents(resources, stage) &&
           m_world->registerNativeResources(resources) && m_combat.registerArsenal(resources) &&
           m_travel.registerRoutes(resources) &&
           m_combat.effects().registerNativeResources(resources) && resources.good();
}

std::optional<NativeStateDigest::Digest>
PlayMementoOriginator::nativeAgreementDigest(NativeDigestProfile* profile) {
    if (profile) {
        profile->samples.clear();
    }
    if (!m_level.isOpen() || m_world == nullptr) {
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
void PlayMementoOriginator::saveControl(PlayControlState& state) const {
    m_party.saveControl(state);
    m_combat.saveControl(state);
    m_cameras.saveControl(state);
    m_travel.saveControl(state);
    m_hudLayer.saveControl(state);
    m_dialogue.saveControl(state);
    m_console.saveControl(state);
    m_shop.saveControl(state);
}
void PlayMementoOriginator::restoreControl(const PlayControlState& state) {
    m_party.restoreControl(state);
    m_combat.restoreControl(state);
    m_cameras.restoreControl(state);
    m_travel.restoreControl(state);
    m_hudLayer.restoreControl(state);
    m_dialogue.restoreControl(state);
    m_console.restoreControl(state);
    m_shop.restoreControl(state);
}
}
