#include "game/scenes/play/PlayTravelFacade.h"

#include <algorithm>

#include "engine/core/Types.h"

#include "game/party/PartyTeleport.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayHudFacade.h"

namespace gdl::game {
bool PlayTravelFacade::cinematicBars() const {
    return m_session.welcome().cutting() ||
           (m_ceremonies.promotion().active() && !ceremoniesWaiting()) || relicCeremonyOn() ||
           m_session.switchCutscene().showing();
}

bool PlayTravelFacade::canPause(s32 player) const {
    return m_session.isOpen() && !m_session.leaving() && !m_dialogue.gateway().active() &&
           !m_session.gameOver().active() && !m_session.switchCutscene().active() &&
           (m_session.world()->imported() == nullptr || !m_dialogue.visiting()) &&
           !m_dialogue.messageActive() && !m_ceremonies.promotion().active() &&
           !m_ceremonies.relics().active() && m_party.actor(player) != nullptr &&
           !m_party.fallen(player);
}

bool PlayTravelFacade::canJoin(s32 player) const {
    return m_session.isOpen() && m_session.world() != nullptr && m_session.world()->isTower() &&
           m_party.actor(player) == nullptr &&
           m_party.size() < static_cast<usize>(PlaySessionContext::kPlayerCount) &&
           !m_session.leaving() && !m_dialogue.gateway().active() &&
           !m_session.gameOver().active() && !m_session.switchCutscene().active() && !spawning() &&
           !m_dialogue.messageActive() && !m_dialogue.visiting() &&
           !m_session.welcome().cutting() && !m_ceremonies.promotion().active() &&
           !relicCeremonyOn();
}

bool PlayTravelFacade::ceremoniesWaiting() const {
    return spawning() || m_dialogue.messageActive();
}

bool PlayTravelFacade::importedScriptHolds() const {
    const auto* imported = m_session.world() != nullptr ? m_session.world()->imported() : nullptr;
    return imported != nullptr && !imported->opponentsReady();
}

bool PlayTravelFacade::relicCeremonyOn() const {
    return m_ceremonies.relics().active() && !ceremoniesWaiting() &&
           (!m_ceremonies.promotion().active() || relicsLead()) &&
           m_session.welcome().intro() != TowerWelcome::Intro::Crystal;
}

bool PlayTravelFacade::relicsLead() const {
    return m_ceremonies.relics().phase() == TowerRelics::Phase::Reveal;
}

TowerCeremonies::Scene PlayTravelFacade::ceremonyScene() {
    return {*m_session.device(),
            *m_session.world(),
            m_party.simulation(),
            m_audio,
            m_combat.effects(),
            m_combat.weapons(),
            m_session.services().unpackedRoot};
}

bool PlayTravelFacade::advanceGatewayDeparture(s32 ticks) {
    if (!m_dialogue.gateway().holding()) {
        return false;
    }
    const GatewayDeparture::Step step = m_dialogue.stepGateway(ticks);
    if (step.sparkle && m_session.device() != nullptr) {
        PartyTeleport::sparkle(*m_session.device(), m_combat.effects(), m_combat.weapons(),
                               m_party.simulation());
    }
    if (step.leave) {
        m_session.planDestination({});
        m_session.depart();
        m_transition.comeUp();
    }
    return true;
}

bool PlayTravelFacade::cancelGatewayDeparture() {
    if (!m_session.isOpen() || !m_dialogue.gateway().active()) {
        return false;
    }
    if (m_dialogue.gateway().departed()) {
        m_session.cancelDeparture();
        m_transition.clearAway();
    }
    m_dialogue.cancelGateway();
    return true;
}

bool PlayTravelFacade::importedOpening() const {
    const auto* imported = m_session.world() ? m_session.world()->imported() : nullptr;
    return imported != nullptr &&
           (spawning() || !imported->opponentsReady() ||
            std::ranges::any_of(m_party.simulation(), [](const PlayerRuntime& player) {
                return !player.departed && player.life == PlayerLife::Standing && player.figure &&
                       player.figure->animator().entering();
            }));
}

PlayTravelFacade::Memento PlayTravelFacade::saveTravel() const {
    Memento saved{};
    m_ceremonies.saveVoices(saved.relicSpeech, saved.promotionSpeech, saved.relicCue,
                            saved.promotionCue);
    saved.transition = m_transition.state();
    return saved;
}
void PlayTravelFacade::restoreSpeech(const Memento& saved) {
    m_ceremonies.restoreVoices(saved.relicSpeech, saved.promotionSpeech, saved.relicCue,
                               saved.promotionCue);
}

void PlayTravelFacade::openCeremonies(LevelWorld& world, const MessageTable& hudStrings) {
    if (world.isTower()) {
        m_ceremonies.open(ceremonyScene(), hudStrings, m_dialogue.strings(), m_portals,
                          m_session.levelBeaten());
    } else if (const auto* imported = world.imported(); imported != nullptr && !m_party.empty()) {
        Vec3 centre{0};
        for (const auto& runtime : m_party.members()) {
            centre += runtime.actor.position();
        }
        centre /= static_cast<f32>(m_party.size());
        if (const auto stage = imported->promotionStage(centre, world.collision())) {
            m_ceremonies.openImported(ceremonyScene(), hudStrings, *stage);
        }
    }
}

void PlayTravelFacade::beginSpawn(RenderDevice& device, const std::optional<WorldCamera>& marker,
                                  bool bossView) {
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
    m_arrival.begin(device, m_combat.weapons(), materialising, marker,
                    bossView ? StartCamera::Mode::Legacy : StartCamera::Mode::Standard,
                    low ? std::optional<Vec3>{(*low + high) * 0.5f} : std::nullopt);
    if (!positions.empty() && !placed) {
        m_audio.playEntrance();
    }
}

void PlayTravelFacade::bindPortals(RenderDevice& device, LevelWorld& world,
                                   const GameServices& services) {
    if (services.levels != nullptr) {
        m_portals.bind(device, world.layout(), world.itemScope(), *services.levels,
                       &world.collision(), world.isTower() ? &m_session.towerAccess() : nullptr);
        for (const ExitPortals::ShutGate& gate : m_portals.shutGates()) {
            world.shutPortalGlow(gate.world, gate.gate);
        }
    }
}

void PlayTravelFacade::bindTransporters(RenderDevice& device, LevelWorld& world, s32 partySize) {
    m_transporters.bind(device, world.layout(), world.itemScope(), partySize, &world.collision());
}

void PlayTravelFacade::updateTransporters(s32 ticks, f32 seconds, bool held,
                                          const PlayCameraChain& cameras, PlayHudFacade& hud) {
    m_transporters.animate(seconds);
    if (held) {
        return;
    }
    for (usize i = 0; i < m_party.size(); ++i) {
        auto& runtime = m_party.simulation()[i];
        auto& actor = runtime.actor;
        auto& transport = runtime.transport;
        if (runtime.life != PlayerLife::Standing || runtime.capture.active() || runtime.ghost) {
            transport.clear();
            continue;
        }
        if (transport.active()) {
            if (auto destination = transport.update(ticks)) {
                if (const auto floor =
                        m_session.world()->collision().floorAt(*destination, 4.0f, 10.0f)) {
                    destination->y = floor->y + PlayerActor::kFootClearance;
                    actor.place(*destination);
                    hud.postHelp(HelpMessages::kTransporter, i);
                } else {
                    transport.cancel();
                }
            }
            continue;
        }
        const auto source =
            m_transporters.contact(actor.position(), actor.radius(), actor.height());
        transport.observeContact(source.has_value());
        if (!source || !transport.armed() ||
            (runtime.figure != nullptr && runtime.figure->animator().entering())) {
            continue;
        }
        if (const auto destination =
                m_transporters.landing(*source, actor.radius(), m_session.world()->collision(),
                                       cameras.cameraFor(actor), PlayCameraChain::cameraView());
            destination && transport.begin(*destination)) {
            const auto sound = LevelTransporters::soundForRealm(m_session.world()->ref().realmId);
            if (!sound.empty()) {
                const auto audioScope =
                    m_audio.soundScope({43, 0, 1, static_cast<u8>(actor.player())}, 1);
                m_audio.playNamed(sound);
            }
        }
    }
}

void PlayTravelFacade::followImportedExit(ImportedLevel& imported) {
    if (imported.travelRequested() && !m_session.leaving()) {
        m_session.planDestination({});
        m_session.depart();
        if (!imported.departure()) {
            beginDeparture();
        }
        const auto native = imported.departure();
        if (!native || native->transportSound) {
            m_audio.playNamed(PortalDeparture::kSound, PortalDeparture::kVolume);
        }
    }
}
}
