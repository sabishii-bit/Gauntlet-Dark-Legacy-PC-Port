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
    PlayPartyFacade::Memento party;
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
    PlayCameraChain::Memento camera;
    TransitionScreen::State transition;
    SpeechTiming relicSpeech;
    SpeechTiming promotionSpeech;
    SoundCueToken relicCue;
    SoundCueToken promotionCue;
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
                      local::child([](auto& scene) -> auto& { return *scene.m_session.world(); },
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
    if (!m_party.registerSnapshot(saved.m_data->party, m_nativeDigestResources)) {
        return std::nullopt;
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
        [[maybe_unused]] const auto& [owner, worldOwner, generation, state, party, world, fixtures,
                                      spawned, opponents, attacks, arsenal, effects, portals,
                                      transporters, departure, arrival, sumner, hud, messages,
                                      sumnerVisit, promotion, relics, bossSequence, audio,
                                      challengeHud, mechanics, camera, transition, relicSpeech,
                                      promotionSpeech, relicCue, promotionCue, namesHeld] = *data;
    }
    measured("control", [&] {
        digest.string("PlayScene.native.11");
        digest.value(m_session.world()->ref());
        digest.value(m_session.simulationTickRate());
        m_session.appendDigest(digest, data ? &data->state : nullptr);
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
        digest.values(view.camera, data ? data->transition : m_travel.transition.state(),
                      data ? data->relicSpeech : m_travel.ceremonies.relicVoice().timing,
                      data ? data->promotionSpeech : m_travel.ceremonies.promotionVoice().timing,
                      data ? data->relicCue : m_travel.ceremonies.relicVoice().cue,
                      data ? data->promotionCue : m_travel.ceremonies.promotionVoice().cue,
                      view.previous, view.seats, view.boss,
                      data ? data->namesHeld : m_hudLayer.names.held());
        return digest.good();
    });
    return digest.good();
}

bool PlayRewindFacade::saveLocal(LocalSnapshot& saved) const {
    if (!m_session.isOpen() || m_session.world() == nullptr) {
        saved.m_data.reset();
        return false;
    }
    if (!saved.m_data) {
        saved.m_data = std::make_unique<LocalSnapshot::Data>();
    }
    auto& data = *saved.m_data;
    data.owner = nullptr;
    data.worldOwner = m_session.world();
    data.generation = m_session.generation();
    m_session.saveControl(data.state);
    m_party.saveLocal(data.party);
    if (!local::save(*this, sceneOwners(), data, local::noValues())) {
        data.owner = nullptr;
        return false;
    }
    m_travel.ceremonies.saveVoices(data.relicSpeech, data.promotionSpeech, data.relicCue,
                                   data.promotionCue);
    data.camera = m_cameras.saveView();
    data.transition = m_travel.transition.state();
    data.namesHeld = m_hudLayer.names.held();
    data.owner = this;
    return true;
}

bool PlayRewindFacade::canRestoreLocal(const LocalSnapshot& saved) const {
    if (!m_session.isOpen() || !saved.m_data || saved.m_data->owner != this ||
        saved.m_data->worldOwner != m_session.world() ||
        saved.m_data->generation != m_session.generation()) {
        return false;
    }
    const auto& data = *saved.m_data;
    if (!m_party.admits(data.party, m_travel.ceremonies)) {
        return false;
    }
    return local::admits(*this, sceneOwners(), data, local::noValues());
}

bool PlayRewindFacade::matchesLocalControl(const LocalSnapshot& saved) const {
    return m_session.isOpen() && m_session.world() != nullptr && saved.m_data &&
           saved.m_data->owner == this && saved.m_data->worldOwner == m_session.world() &&
           saved.m_data->generation == m_session.generation() &&
           m_session.matches(saved.m_data->state);
}

bool PlayRewindFacade::restoreLocal(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    const auto& data = *saved.m_data;
    local::restore(*this, sceneOwners(), data, local::noValues());
    m_travel.ceremonies.restoreVoices(data.relicSpeech, data.promotionSpeech, data.relicCue,
                                      data.promotionCue);
    m_session.restoreControl(data.state);
    m_party.restoreLocal(data.party, m_travel.ceremonies);
    m_cameras.restoreView(data.camera);
    m_travel.transition.restoreLocal(data.transition);
    m_hudLayer.names.restoreHeld(data.namesHeld);
    return true;
}

bool PlayRewindFacade::nativePresentationReady() const {
    if (!m_session.isOpen() || m_session.world() == nullptr || !m_dialogue.messages.nativeReady() ||
        (m_session.world()->isTower() &&
         !m_dialogue.sumnerVisit.nativeReady(m_dialogue.messages.text()))) {
        return false;
    }

    return m_party.presentationReady();
}

bool PlayRewindFacade::registerNativeDigestResources() {
    auto& resources = m_nativeDigestResources;
    if (!resources.good() || m_session.world() == nullptr || m_session.device() == nullptr ||
        !resources.registerBuiltinTexture(m_session.device()->whiteTexture(), "opaque-white")) {
        return false;
    }
    const auto archive = [&](const ItemArchive& source, std::string_view key) {
        return !source.loaded() || resources.registerArchive(source, key);
    };
    const auto stage = std::format("stage/{}", m_session.world()->ref().name);
    usize slot = 0;
    for (const auto* source : m_session.world()->itemScope().archives()) {
        if (!archive(*source, std::format("{}/items/{}", stage, slot++))) {
            return false;
        }
    }
    if (!archive(m_session.world()->powerups(), "powerups") ||
        !archive(m_combat.weapons, "weapons") ||
        !resources.registerTextures(m_staticTextures, "static") ||
        (!m_session.world()->realmItems().loaded() &&
         !resources.registerTextures(m_session.world()->realmItems().textures,
                                     stage + "/empty-realm")) ||
        !resources.registerTextures(m_session.world()->textures(), stage + "/textures") ||
        !resources.registerCollision(m_session.world()->collision(), stage) ||
        !resources.registerLayout(m_session.world()->layout(), stage) ||
        !resources.registerHazards(m_session.world()->hazards(), stage)) {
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
    if (!m_party.registerFigures(resources)) {
        return false;
    }
    if (!m_travel.ceremonies.registerRetainedFigures(resources)) {
        return false;
    }
    return m_combat.opponents.critters().registerNativeResources(resources, stage + "/critters") &&
           m_combat.opponents.bosses().registerNativeResources(resources, stage + "/bosses") &&
           m_combat.opponents.generators().registerNativeResources(resources) &&
           m_combat.opponents.statues().registerNativeResources(resources) &&
           m_session.world()->registerNativeResources(resources) &&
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
    if (!m_session.isOpen() || m_session.world() == nullptr) {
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
