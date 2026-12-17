#include "game/scenes/play/PlayRenderFacade.h"

#include <algorithm>

#include "engine/core/Types.h"
#include "engine/render/AmbientOcclusion.h"
#include "engine/render/DepthOfField.h"

#include "game/party/PartyLighting.h"

namespace gdl::game {
void PlayRenderFacade::gatherLights() {
    PartyLighting::gather(lights, m_combat.effects, m_combat.opponents, m_party.simulation(),
                          m_session.world()->level());
    if (const auto* imported = m_session.world()->imported()) {
        const auto native = imported->pointLights();
        lights.insert(lights.begin(), native.begin(), native.end());
        if (lights.size() > WorldLighting::kMostPoints) {
            lights.resize(WorldLighting::kMostPoints);
        }
    }
    m_session.world()->setPointLights(lights);
}

PartyFigures::Scene PlayRenderFacade::figureScene(f32 frameBlend) {
    return {.world = *m_session.world(),
            .weapons = m_combat.weapons,
            .departure = m_travel.departure,
            .frameBlend = frameBlend,
            .occupiedHand = m_combat.bossSequence.occupiedHand()};
}

void PlayRenderFacade::drawShadows(RenderDevice& device, const Mat4& clip, const Vec3& eye,
                                   f32 frameBlend, f32 opponentBlend) {
    PartyFigures::drawShadows(device, m_party.simulation(), figureScene(frameBlend), clip, eye);
    m_combat.opponents.enemies().drawShadows(device, clip, eye, m_session.world()->lighting(),
                                             opponentBlend);
    m_combat.opponents.critters().drawShadows(device, clip, eye, m_session.world()->lighting(),
                                              opponentBlend);
    m_combat.opponents.bosses().drawShadow(device, clip, eye, m_session.world()->lighting(),
                                           opponentBlend);
}

void PlayRenderFacade::render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth,
                              f32 frameHeight, bool optionsOpen, f32 frameBlend) {
    if (!m_session.isOpen() || m_session.world() == nullptr ||
        m_session.services().config == nullptr) {
        return;
    }
    const GameConfig& config = *m_session.services().config;
    m_dialogue.messages.prepare(device);
    const bool hintsShown = m_dialogue.hintScrollShown();
    if (hintsShown) {
        m_dialogue.sumnerVisit.prepare(device);
    }
    gatherLights();
    const f32 effectBlend = optionsOpen ? -1.0f : frameBlend;
    const f32 opponentBlend = m_session.opponentsAdvanced() ? effectBlend : -1.0f;
    const f32 projectileBlend = m_session.projectilesAdvanced() ? effectBlend : -1.0f;
    frameBlend = optionsOpen || frameBlend < 0 ? 1.0f : std::clamp(frameBlend, 0.0f, 1.0f);
    const WorldCamera currentCamera = m_cameras.viewCamera();
    const std::optional<WorldCamera>& previousView = m_cameras.previousViewCamera();
    WorldCamera camera = m_cameras.cameraContinuous() && previousView
                             ? currentCamera.interpolate(*previousView, frameBlend)
                             : currentCamera;
    if (!m_cameras.overridden() && !m_cameras.scriptedCamera()) {
        if (const auto* imported = m_session.world()->imported()) {
            if (const auto sampled = imported->camera(effectBlend)) {
                const f32 distance = std::max(
                    1.0f, glm::distance(sampled->position, m_cameras.sharedCamera().attention()));
                camera = m_session.shake().apply(*sampled,
                                                 sampled->position + sampled->forward() * distance);
            }
        }
    }
    const f32 horizontalFov =
        m_session.world()->imported()
            ? m_session.world()->imported()->horizontalFov(config.horizontalFovRadians())
            : config.horizontalFovRadians();
    const Mat4 clip = camera.clipTransform(horizontalFov, frameWidth, frameHeight, frameProjection);
    m_cameras.present(clip, camera, effectBlend);
    const CameraFrame companionCamera = CameraFrame::of(camera);
    const SelectionHighlight highlight{camera.position};
    const auto nativeDeparture = m_session.world()->imported()
                                     ? m_session.world()->imported()->departure(frameBlend)
                                     : std::nullopt;
    const SceneFog previousFog = device.sceneFog();
    device.setSceneFog(nativeDeparture && nativeDeparture->fog ? *nativeDeparture->fog
                                                               : SceneFog{});
    markSelection(&highlight);
    m_session.world()->drawOpaque(device, clip, camera, effectBlend);
    m_console.spawned.draw(device, clip, m_session.world()->lighting());
    m_travel.ceremonies.relics().draw(device, clip, m_session.world()->lighting(), camera,
                                      effectBlend);
    m_dialogue.sumner.draw(device, clip, m_session.world()->lighting(), effectBlend);
    figures.draw(device, m_party.simulation(), figureScene(frameBlend), clip, companionCamera);
    m_travel.portals.draw(device, clip, m_session.world()->lighting(), &companionCamera,
                          TreeModel::Pass::DepthWriting);
    m_travel.transporters.draw(device, clip, m_session.world()->lighting(), effectBlend);
    const CameraFrame effectCamera = companionCamera;
    m_combat.fixtures.draw(device, clip, m_session.world()->lighting(), &effectCamera, effectBlend);
    m_combat.opponents.statues().draw(device, clip, m_session.world()->lighting(), &effectCamera);
    const bool importedOpponentsReady = !m_travel.importedOpening();
    if (importedOpponentsReady) {
        m_combat.opponents.importedActors().draw(device, clip, m_session.world()->lighting(),
                                                 &effectCamera, TreeModel::Pass::DepthWriting,
                                                 opponentBlend);
    }
    m_combat.opponents.generators().draw(device, clip, m_session.world()->lighting(), opponentBlend,
                                         TreeModel::Pass::Opaque);
    m_combat.opponents.enemies().draw(device, clip, m_session.world()->lighting(),
                                      figures.hitFlash(), &m_combat.weapons, &effectCamera,
                                      opponentBlend, TreeModel::Pass::DepthWriting);
    m_combat.opponents.critters().draw(device, clip, m_session.world()->lighting(), nullptr,
                                       &effectCamera, opponentBlend,
                                       m_session.services().config->combat.enemyHealthBars);

    m_combat.opponents.bosses().draw(device, clip,
                                     m_combat.opponents.bosses().legend().darkens()
                                         ? m_session.world()->fullLighting()
                                         : m_session.world()->lighting(),
                                     m_combat.bossSequence.frozenTexture(), opponentBlend);

    m_combat.opponents.generators().draw(device, clip, m_session.world()->lighting(), opponentBlend,
                                         TreeModel::Pass::Blended);

    figures.draw(device, m_party.simulation(), figureScene(frameBlend), clip, companionCamera,
                 PartyFigures::Bodies::Translucent);
    if (config.display.ambientOcclusion) {
        AmbientOcclusion occlusion;
        occlusion.clipToView = camera.view() * glm::inverse(clip);
        device.applyAmbientOcclusion(occlusion);
    }

    drawShadows(device, clip, camera.position, frameBlend, opponentBlend);
    m_session.world()->drawDeferred(device, clip, camera, effectBlend);
    if (importedOpponentsReady) {
        m_combat.opponents.importedActors().draw(device, clip, m_session.world()->lighting(),
                                                 &effectCamera, TreeModel::Pass::Effects,
                                                 opponentBlend);
    }

    m_combat.opponents.enemies().draw(device, clip, m_session.world()->lighting(),
                                      figures.hitFlash(), &m_combat.weapons, &effectCamera,
                                      opponentBlend, TreeModel::Pass::Effects);
    if (!m_combat.mechanics.empty()) {
        const std::vector<SwarmBodyView> swarm = m_combat.opponents.swarmBodies();
        m_combat.mechanics.drawWorld({.device = device,
                                      .clip = clip,
                                      .camera = effectCamera,
                                      .paused = optionsOpen,
                                      .bodies = swarm,
                                      .weapons = &m_combat.weapons});
    }
    m_travel.portals.draw(device, clip, m_session.world()->lighting(), &effectCamera,
                          TreeModel::Pass::Effects);
    m_combat.fixtures.drawEffects(device, clip, m_session.world()->lighting(), &effectCamera,
                                  effectBlend);
    PartyFigures::drawEffects(device, m_party.simulation(), figureScene(frameBlend), clip,
                              effectCamera);

    if (!m_travel.ceremoniesWaiting() && !m_travel.relicsLead() &&
        !m_travel.importedScriptHolds()) {
        m_travel.ceremonies.promotion().draw(device, clip, m_session.world()->lighting(),
                                             effectBlend);
    }
    if (m_travel.relicCeremonyOn()) {
        m_travel.ceremonies.relics().drawWizard(device, clip, m_session.world()->lighting(), camera,
                                                effectBlend);
    }

    const auto drawVictoryWizard = [&] {
        m_combat.bossSequence.victory().drawWizard(device, clip, m_session.world()->lighting(),
                                                   &effectCamera, effectBlend);
    };
    const bool wizardNearer =
        m_combat.bossSequence.victory().state().wizardShown() &&
        glm::distance(camera.position, m_combat.bossSequence.victorySubject().position) <
            glm::distance(camera.position, m_combat.bossSequence.shardPosition());
    if (!wizardNearer) {
        drawVictoryWizard();
    }
    m_combat.opponents.missiles().draw(device, clip, m_session.world()->lighting(), &effectCamera);
    m_combat.arsenal.missiles().draw(device, clip, m_session.world()->lighting(), &effectCamera,
                                     projectileBlend);
    const auto bossAttachments = m_combat.opponents.presentedBossEffects(opponentBlend);
    m_combat.effects.draw(device, clip, m_session.world()->fullLighting(), &effectCamera,
                          effectBlend, bossAttachments);
    if (wizardNearer) {
        drawVictoryWizard();
    }
    m_travel.arrival.drawEffects(device, clip, m_session.world()->lighting(), effectBlend);
    if (const auto& selection = picking.selection();
        selection.has_value() && selection->kind == SceneSelection::Kind::Object) {
        if (const auto* imported = m_session.world()->imported()) {
            imported->highlightObject(device, clip, camera, effectBlend, selection->id, highlight);
        } else {
            m_session.world()->scene().drawHighlight(device, clip,
                                                     static_cast<usize>(selection->id), highlight);
        }
    }
    markSelection(nullptr);
    device.setSceneFog(previousFog);
    if (config.display.bloom) {
        device.applyBloom();
    }
    if (config.display.depthOfField) {
        DepthOfField blur;
        const Mat4 view = camera.view();
        blur.clipToView = view * glm::inverse(clip);

        for (const auto& player : m_party.members()) {
            if (!player.departed && player.life == PlayerLife::Standing) {
                const Vec3 position =
                    player.previous.continuous
                        ? glm::mix(player.previous.position, player.actor.position(), frameBlend)
                        : player.actor.position();
                const f32 distance = (view * Vec4{position, 1.0f}).z;
                blur.focusEnd = std::max(blur.focusEnd, distance + player.actor.height() * 3.0f);
            }
        }
        blur.transition = std::max(20.0f, blur.focusEnd);
        device.applyDepthOfField(blur);
    }
    if (config.camera.compass && !optionsOpen && !m_hudLayer.menuOver &&
        !m_session.gameOver().active() && !m_hudLayer.hudHidden) {
        m_hudLayer.compass.draw(device, clip, camera, horizontalFov, frameWidth / frameHeight,
                                m_session.world()->lighting());
    }
    m_hudLayer.overlay(device, frameProjection, frameWidth, frameHeight, optionsOpen, frameBlend,
                       clip, camera, nativeDeparture, hintsShown);
}

ScenePicking::Scene PlayRenderFacade::pickingScene() {
    return {m_session.world(), m_combat.opponents, m_combat.fixtures, m_party.simulation(),
            m_console.spawned};
}

std::optional<SceneSelection> PlayRenderFacade::pick(Vec2 cursor) {
    if (!m_session.isOpen() || m_session.world() == nullptr ||
        !m_cameras.presentedClip().has_value()) {
        return std::nullopt;
    }
    return ScenePicking::pick(pickingScene(), cursor, *m_cameras.presentedClip(),
                              m_cameras.presentedView(), m_cameras.presentedWorldAlpha());
}

void PlayRenderFacade::markSelection(const SelectionHighlight* highlight) {
    picking.markSelection(pickingScene(), highlight);
}
}
