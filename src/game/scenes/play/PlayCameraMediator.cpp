#include "game/scenes/play/PlayCameraMediator.h"

#include <algorithm>

#include "engine/core/Types.h"

#include "game/camera/CameraMovementLimit.h"
#include "game/party/PartyMotion.h"
#include "game/players/CursorAim.h"

namespace gdl::game {
bool PlayCameraMediator::relocate(const Vec3& position) {
    constexpr f32 kLift = 1.0f;
    if (m_session.world == nullptr) {
        return false;
    }
    std::vector<CameraSubject> subjects;
    for (PlayerRuntime& runtime : m_party.players) {
        if (runtime.life != PlayerLife::Standing) {
            continue;
        }

        const auto apart = static_cast<f32>(subjects.size()) * PartyMotion::kStartSpacing;
        runtime.actor.place(position + Vec3{apart, kLift, 0.0f});
        runtime.actor.settle(m_session.world->collision());
        runtime.fixtureSpot.reset();
        subjects.push_back(CameraSubject{runtime.actor.position(), runtime.actor.followPoint(),
                                         runtime.actor.height() * 0.5f});
    }
    if (subjects.empty()) {
        return false;
    }
    follow.reset(subjects, m_session.world->cameraMarkers(), m_session.world->cameraRange(),
                 cameraView());
    resetSeatCameras(subjects, m_session.world->cameraMarkers(), m_session.world->cameraRange());
    if (auto* imported = m_session.world->imported()) {
        imported->resetCamera(subjects);
    }
    return true;
}

void PlayCameraMediator::setViewOverride(const std::optional<WorldCamera>& camera) {
    viewOverride = camera;
}

void PlayCameraMediator::watchOpponents(bool standPlaced) {
    CameraView view = cameraView();
    const WorldCamera camera = simulationCamera();
    Vec3 attention = bossCameraOn() ? m_session.sim.bossCamera.attention() : follow.attention();
    if (const auto* imported = m_session.world->imported()) {
        attention = imported->cameraAttention().value_or(attention);
        view.horizontalFov = imported->horizontalFov(view.horizontalFov);
    }
    if (m_session.sim.switchCutscene.showing()) {
        attention = camera.position;
    }
    const auto volume = ViewVolume::of(camera, view.horizontalFov, view.aspect);
    if (auto* imported = m_session.world->imported()) {
        imported->watch(volume);
    }
    if (soloViewActive() && !scriptedCamera()) {
        ViewSet views;
        for (usize i = 0; i < m_party.players.size(); ++i) {
            const s32 seat = m_party.players[i].actor.player();
            if (m_party.isDown(i) || seat < 0 || seat >= PlaySessionState::kPlayerCount) {
                continue;
            }
            views.add(ViewVolume::of(cameraOfSeat(seat), view.horizontalFov, view.aspect),
                      seatCamera(seat).attention());
        }
        if (views.count > 0) {
            m_combat.opponents.watch(views, standPlaced);
            return;
        }
    }
    m_combat.opponents.watch(volume, attention, standPlaced);
}

void PlayCameraMediator::advanceCameras(f32 seconds, const std::vector<CameraSubject>& subjects) {
    std::vector<CameraSubject> followed;
    for (usize i = 0; i < subjects.size(); ++i) {
        if (!m_party.isDown(i)) {
            followed.push_back(subjects[i]);
        }
    }
    if (const LevelInfo* level = m_session.world->level();
        level != nullptr && level->bossCamera.has_value() && bossCameraOn()) {
        m_session.sim.bossCamera.update(bossSubject(), followed.empty() ? subjects : followed,
                                        *level->bossCamera, cameraView(), seconds,
                                        m_session.world->cameraMarkers());
    } else {
        follow.update(followed.empty() ? subjects : followed, m_session.world->cameraMarkers(),
                      m_session.world->cameraRange(), cameraView(), seconds);
    }
    if (m_session.sim.soloCameras) {
        followSeatCameras(subjects, seconds);
    }
    if (auto* imported = m_session.world->imported()) {
        const auto& boss = m_combat.opponents.bosses();
        const auto view = boss.view();
        if (view.alive && boss.position()) {
            imported->trackBoss(bossSubject());
        } else if (view.awake) {
            imported->trackBoss(std::nullopt);
        }
        imported->followCamera(followed.empty() ? subjects : followed, seconds);
    }
}

std::optional<Vec3> PlayCameraMediator::cursorAim(Vec2 cursor, const Vec3& position) const {
    return m_session.world != nullptr && presentedClip
               ? cursorAimDirection(cursor, *presentedClip, position)
               : std::nullopt;
}

bool PlayCameraMediator::scriptedCamera() const {
    return m_session.sim.switchCutscene.showing() || m_travel.arrival.camera().active() ||
           m_session.sim.welcome.camera().has_value() ||
           (m_travel.ceremonies.promotion().active() && !m_travel.importedScriptHolds()) ||
           m_travel.relicCeremonyOn();
}

bool PlayCameraMediator::cameraContinuous() const {
    return !viewOverride && previousViewCamera().has_value() && !scriptedCamera() &&
           previousBossCamera == bossCameraOn();
}

const std::optional<WorldCamera>& PlayCameraMediator::previousViewCamera() const {
    return soloViewActive() && !scriptedCamera() ? previousSeatView : previousCamera;
}

WorldCamera PlayCameraMediator::viewCamera() const {
    return viewOverride.value_or(presentedCamera());
}

bool PlayCameraMediator::soloViewActive() const {
    return m_session.sim.soloCameras && m_session.world != nullptr &&
           m_session.world->imported() == nullptr && !bossCameraOn();
}

const TowerCamera& PlayCameraMediator::seatCamera(s32 seat) const {
    return seats.camera(seat);
}

WorldCamera PlayCameraMediator::cameraOfSeat(s32 seat) const {
    const TowerCamera& own = seatCamera(seat);
    return m_session.sim.shake.apply(own.camera(), own.attention());
}

WorldCamera PlayCameraMediator::presentedCamera() const {
    if (soloViewActive() && !scriptedCamera()) {
        if (const s32 seat = seats.presented(m_party.players); seat >= 0) {
            return cameraOfSeat(seat);
        }
    }
    return simulationCamera();
}

WorldCamera PlayCameraMediator::cameraFor(const PlayerActor& actor) const {
    const s32 seat = actor.player();
    if (soloViewActive() && !scriptedCamera() && seat >= 0 &&
        seat < PlaySessionState::kPlayerCount) {
        return cameraOfSeat(seat);
    }
    return simulationCamera();
}

std::vector<f32> PlayCameraMediator::movementYaws(f32 shared) const {
    std::vector<f32> yaws(m_party.players.size(), shared);
    if (!soloViewActive()) {
        return yaws;
    }
    for (usize i = 0; i < m_party.players.size(); ++i) {
        const s32 seat = m_party.players[i].actor.player();
        if (seat >= 0 && seat < PlaySessionState::kPlayerCount) {
            yaws[i] = seatCamera(seat).yaw();
        }
    }
    return yaws;
}

u8 PlayCameraMediator::arrowOwnSeats() const {
    if (soloViewActive() && !scriptedCamera()) {
        if (const s32 seat = seats.presented(m_party.players); seat >= 0) {
            return static_cast<u8>(1U << static_cast<u32>(seat));
        }
    }
    return m_session.localSeats;
}

PlayCameraMediator::SeatCameraStates PlayCameraMediator::seatCameraStates() const {
    return seats.states();
}

std::vector<CameraSubject> PlayCameraMediator::partySubjects(const Vec3& displacement) const {
    std::vector<CameraSubject> subjects;
    subjects.reserve(m_party.players.size());
    for (const PlayerRuntime& runtime : m_party.players) {
        const auto& actor = runtime.actor;
        subjects.push_back({actor.position() + displacement, actor.followPoint() + displacement,
                            actor.height() * 0.5f});
    }
    return subjects;
}

void PlayCameraMediator::resetSeatCameras(std::span<const CameraSubject> subjects,
                                          std::span<const WorldLocator> markers,
                                          const CameraRange& range) {
    seats.reset(m_party.players, subjects, markers, range, cameraView());
}

void PlayCameraMediator::followSeatCameras(std::span<const CameraSubject> subjects, f32 seconds) {
    seats.follow(m_party.players, subjects, m_session.world->cameraMarkers(),
                 m_session.world->cameraRange(), cameraView(), seconds);
}

void PlayCameraMediator::snapSeatCameras(std::span<const CameraSubject> subjects) {
    seats.snap(m_party.players, subjects, m_session.world->cameraRange());
}

WorldCamera PlayCameraMediator::simulationCamera() const {
    if (const auto& camera = m_session.sim.switchCutscene.camera();
        m_session.sim.switchCutscene.showing() && camera.has_value()) {
        return *camera;
    }
    if (m_travel.arrival.camera().active()) {
        return m_travel.arrival.camera().camera();
    }
    if (const auto cut = m_session.sim.welcome.camera()) {
        return *cut;
    }
    if (const auto& promotion = m_travel.ceremonies.promotion().camera();
        promotion.has_value() && !m_travel.ceremoniesWaiting() &&
        m_travel.ceremonies.promotion().active() && !m_travel.relicsLead() &&
        !m_travel.importedScriptHolds()) {
        return *promotion;
    }
    if (const auto& ceremony = m_travel.ceremonies.relics().camera();
        ceremony.has_value() && m_travel.relicCeremonyOn()) {
        return *ceremony;
    }
    if (m_session.world != nullptr) {
        if (const auto* imported = m_session.world->imported()) {
            if (const auto camera = imported->camera()) {
                const f32 distance =
                    std::max(1.0f, glm::distance(camera->position, follow.attention()));
                return m_session.sim.shake.apply(*camera,
                                                 camera->position + camera->forward() * distance);
            }
        }
    }
    return bossCameraOn() ? m_session.sim.shake.apply(m_session.sim.bossCamera.camera(),
                                                      m_session.sim.bossCamera.attention())
                          : m_session.sim.shake.apply(follow.camera(), follow.attention());
}

bool PlayCameraMediator::bossCameraOn() const {
    const LevelInfo* level = m_session.world != nullptr ? m_session.world->level() : nullptr;
    return level != nullptr && level->bossCamera.has_value() &&
           (m_combat.opponents.bosses().present() || m_combat.bossSequence.fallen());
}

BossCameraSubject PlayCameraMediator::bossSubject() const {
    BossCameraSubject subject;
    if (m_combat.bossSequence.victory().state().running()) {
        return m_combat.bossSequence.victorySubject();
    }
    if (!m_combat.opponents.bosses().present() && m_combat.bossSequence.fallen()) {
        return m_combat.bossSequence.restSubject();
    }
    if (const Vec3* at = m_combat.opponents.bosses().position(); at != nullptr) {
        subject.position = *at;
    }
    subject.facing = m_combat.opponents.bosses().facing();
    subject.radius = m_combat.opponents.bosses().radius();
    subject.height = m_combat.opponents.bosses().height();
    subject.attentionOffset = m_combat.opponents.bosses().cameraOffset();
    subject.baseAttention = m_combat.opponents.bosses().spawnRoot();

    subject.engaged = m_combat.opponents.bosses().view().engaged;
    return subject;
}

CameraView PlayCameraMediator::cameraView() {
    return {};
}

Vec3 PlayCameraMediator::limitStep(usize index, const Vec3& before, const Vec3& after) const {
    if (soloViewActive()) {
        return after;
    }

    const usize standing = m_party.standingCount();
    if (!bossCameraOn() && standing <= 1) {
        return after;
    }

    auto camera = bossCameraOn() ? m_session.sim.bossCamera.camera()
                                 : follow.heldView(standing, m_session.world->cameraMarkers(),
                                                   m_session.world->cameraRange());
    auto attention = bossCameraOn() ? m_session.sim.bossCamera.attention() : follow.attention();
    auto projection = cameraView();
    if (const auto* imported = m_session.world->imported()) {
        projection.horizontalFov = imported->horizontalFov(projection.horizontalFov);
        if (const auto native = imported->camera()) {
            camera = *native;

            attention = imported->cameraAttention().value_or(attention);
        }
    }
    const auto& actor = m_party.players[index].actor;
    return CameraMovementLimit::constrain(before, after, attention, camera, projection,
                                          actor.followPoint() - actor.position());
}

void PlayCameraMediator::capture() {
    previousCamera = scriptedCamera() ? std::nullopt : std::optional{simulationCamera()};
    previousSeatView =
        soloViewActive() && !scriptedCamera() ? std::optional{presentedCamera()} : std::nullopt;
    previousBossCamera = bossCameraOn();
}
}
