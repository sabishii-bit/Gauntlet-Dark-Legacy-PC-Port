#include "game/scenes/play/PlayRenderFacade.h"

#include <algorithm>

#include "engine/core/Types.h"
#include "engine/render/AmbientOcclusion.h"
#include "engine/render/DepthOfField.h"

#include "game/level/LFCampaign.h"
#include "game/party/PartyLighting.h"

namespace gdl::game {
void PlayRenderFacade::gatherLights() {
    PartyLighting::gather(m_lights, m_combat.effects(), m_combat.opponents(), m_party.members(),
                          m_world->level());
    if (const auto* imported = m_world->imported()) {
        const auto native = imported->pointLights();
        m_lights.insert(m_lights.begin(), native.begin(), native.end());
        if (m_lights.size() > WorldLighting::kMostPoints) {
            m_lights.resize(WorldLighting::kMostPoints);
        }
    }
    // Party lanterns and transient gameplay effects have priority over authored lights.
    if (const auto* stage = m_level.services().campaignStage(m_world->ref())) {
        for (const auto& light : stage->points) {
            if (m_lights.size() >= WorldLighting::kMostPoints) {
                break;
            }
            m_lights.push_back(light);
        }
    }
    m_world->setPointLights(m_lights);
}

void PlayRenderFacade::drawShadows(RenderDevice& device, const Mat4& clip, const Vec3& eye,
                                   f32 frameBlend, f32 opponentBlend) {
    m_combat.drawPartyShadows(device, m_travel.departure(), frameBlend, clip, eye);
    m_combat.opponents().enemies().drawShadows(device, clip, eye, m_world->lighting(),
                                               opponentBlend);
    m_combat.opponents().critters().drawShadows(device, clip, eye, m_world->lighting(),
                                                opponentBlend);
    m_combat.bosses().drawShadow(device, clip, eye, m_world->lighting(), opponentBlend);
}

void PlayRenderFacade::render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth,
                              f32 frameHeight, bool optionsOpen, f32 frameBlend) {
    if (!m_level.isOpen() || m_world == nullptr || m_level.services().config == nullptr) {
        return;
    }
    const GameConfig& config = *m_level.services().config;
    const bool hintsShown = m_dialogue.prepare(device);
    gatherLights();
    const bool frozen = optionsOpen || m_dialogue.messageActive() ||
                        (m_dialogue.visiting() && m_dialogue.liveHintReader() < 0);
    const f32 effectBlend = frozen ? -1.0f : frameBlend;
    const f32 opponentBlend = m_combat.opponentsAdvanced() ? effectBlend : -1.0f;
    const f32 projectileBlend = m_combat.projectilesAdvanced() ? effectBlend : -1.0f;
    frameBlend = frozen || frameBlend < 0 ? 1.0f : std::clamp(frameBlend, 0.0f, 1.0f);
    const WorldCamera currentCamera = m_cameras.viewCamera();
    const std::optional<WorldCamera>& previousView = m_cameras.previousViewCamera();
    WorldCamera camera = m_cameras.cameraContinuous() && previousView
                             ? currentCamera.interpolate(*previousView, frameBlend)
                             : currentCamera;
    if (!m_cameras.overridden() && !m_cameras.scriptedCamera()) {
        if (const auto* imported = m_world->imported()) {
            if (const auto sampled = imported->camera(effectBlend)) {
                const f32 distance = std::max(
                    1.0f, glm::distance(sampled->position, m_cameras.sharedCamera().attention()));
                camera = m_combat.shake().apply(*sampled,
                                                sampled->position + sampled->forward() * distance);
            }
        }
    }
    const f32 horizontalFov =
        m_world->imported() ? m_world->imported()->horizontalFov(config.horizontalFovRadians())
                            : config.horizontalFovRadians();
    const Mat4 clip = camera.clipTransform(horizontalFov, frameWidth, frameHeight, frameProjection);
    m_cameras.present(clip, camera, effectBlend);
    const CameraFrame companionCamera = CameraFrame::of(camera);
    const SelectionHighlight highlight{camera.position};
    const auto nativeDeparture =
        m_world->imported() ? m_world->imported()->departure(frameBlend) : std::nullopt;
    const SceneFog previousFog = device.sceneFog();
    device.setSceneFog(nativeDeparture && nativeDeparture->fog ? *nativeDeparture->fog
                                                               : SceneFog{});
    markSelection(&highlight);
    m_world->drawOpaque(device, clip, camera, effectBlend);
    m_console.drawObjects(device, clip);
    m_travel.relics().draw(device, clip, m_world->lighting(), camera, effectBlend);
    m_dialogue.drawFigure(device, clip, effectBlend);
    m_combat.drawBodies(m_figures, device, m_travel.departure(), frameBlend, clip, companionCamera);
    m_travel.portals().draw(device, clip, m_world->lighting(), &companionCamera,
                            TreeModel::Pass::DepthWriting);
    m_travel.transporters().draw(device, clip, m_world->lighting(), effectBlend);
    const CameraFrame effectCamera = companionCamera;
    const bool importedOpponentsReady = !m_travel.importedOpening();
    m_combat.drawFighters(m_figures, device, clip, effectCamera, opponentBlend, effectBlend,
                          importedOpponentsReady);
    m_combat.drawBodies(m_figures, device, m_travel.departure(), frameBlend, clip, companionCamera,
                        PartyFigures::Bodies::Translucent);
    if (config.display.ambientOcclusion) {
        AmbientOcclusion occlusion;
        occlusion.clipToView = camera.view() * glm::inverse(clip);
        device.applyAmbientOcclusion(occlusion);
    }

    drawShadows(device, clip, camera.position, frameBlend, opponentBlend);
    m_world->drawDeferred(device, clip, camera, effectBlend);
    m_combat.drawFighterEffects(m_figures, device, clip, effectCamera, opponentBlend,
                                importedOpponentsReady, optionsOpen);
    m_travel.portals().draw(device, clip, m_world->lighting(), &effectCamera,
                            TreeModel::Pass::Effects);
    m_combat.drawFixtureEffects(device, clip, m_world->lighting(), &effectCamera, effectBlend);
    m_combat.drawPartyEffects(device, m_travel.departure(), frameBlend, clip, effectCamera);

    if (!m_travel.ceremoniesWaiting() && !m_travel.relicsLead() &&
        !m_travel.importedScriptHolds()) {
        m_travel.promotion().draw(device, clip, m_world->lighting(), effectBlend);
    }
    if (m_travel.relicCeremonyOn()) {
        m_travel.relics().drawWizard(device, clip, m_world->lighting(), camera, effectBlend);
    }

    const auto drawVictoryWizard = [&] {
        m_combat.bossSequence().victory().drawWizard(device, clip, m_world->lighting(),
                                                     &effectCamera, effectBlend);
    };
    const bool wizardNearer =
        m_combat.bossSequence().victory().state().wizardShown() &&
        glm::distance(camera.position, m_combat.bossSequence().victorySubject().position) <
            glm::distance(camera.position, m_combat.bossSequence().shardPosition());
    if (!wizardNearer) {
        drawVictoryWizard();
    }
    m_combat.opponents().missiles().draw(device, clip, m_world->lighting(), &effectCamera);
    m_combat.missiles().draw(device, clip, m_world->lighting(), &effectCamera, projectileBlend);
    m_combat.drawEffects(device, clip, effectCamera, opponentBlend, effectBlend);
    if (wizardNearer) {
        drawVictoryWizard();
    }
    m_travel.arrival().drawEffects(device, clip, m_world->lighting(), effectBlend);
    if (const auto& selection = m_picking.selection();
        selection.has_value() && selection->kind == SceneSelection::Kind::Object) {
        if (const auto* imported = m_world->imported()) {
            imported->highlightObject(device, clip, camera, effectBlend, selection->id, highlight);
        } else {
            m_world->scene().drawHighlight(device, clip, static_cast<usize>(selection->id),
                                           highlight);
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
    if (config.camera.compass && !optionsOpen) {
        m_hudLayer.drawCompass(device, clip, camera, horizontalFov, frameWidth / frameHeight);
    }
    m_hudLayer.overlay(device, frameProjection, frameWidth, frameHeight, optionsOpen, frameBlend,
                       clip, camera, nativeDeparture, hintsShown);
}

std::optional<SceneSelection> PlayRenderFacade::pick(Vec2 cursor) {
    if (!m_level.isOpen() || m_world == nullptr || !m_cameras.presentedClip().has_value()) {
        return std::nullopt;
    }
    return m_console.pick(cursor, *m_cameras.presentedClip(), m_cameras.presentedView(),
                          m_cameras.presentedWorldAlpha());
}

void PlayRenderFacade::markSelection(const SelectionHighlight* highlight) {
    m_console.markSelection(m_picking, highlight);
}
}
