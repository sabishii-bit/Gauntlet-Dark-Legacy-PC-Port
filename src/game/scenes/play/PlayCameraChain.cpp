#include "game/scenes/play/PlayCameraChain.h"

#include <algorithm>
#include <array>

#include "engine/core/Types.h"

#include "game/camera/CameraMovementLimit.h"
#include "game/party/PartyMotion.h"
#include "game/players/CursorAim.h"

namespace gdl::game {
bool PlayCameraChain::relocate(const Vec3& position) {
    constexpr f32 kLift = 1.0f;
    if (m_session.world() == nullptr) {
        return false;
    }
    std::vector<CameraSubject> subjects;
    for (PlayerRuntime& runtime : m_party.players) {
        if (runtime.life != PlayerLife::Standing) {
            continue;
        }

        const auto apart = static_cast<f32>(subjects.size()) * PartyMotion::kStartSpacing;
        runtime.actor.place(position + Vec3{apart, kLift, 0.0f});
        runtime.actor.settle(m_session.world()->collision());
        runtime.fixtureSpot.reset();
        subjects.push_back(CameraSubject{runtime.actor.position(), runtime.actor.followPoint(),
                                         runtime.actor.height() * 0.5f});
    }
    if (subjects.empty()) {
        return false;
    }
    m_follow.reset(subjects, m_session.world()->cameraMarkers(), m_session.world()->cameraRange(),
                   cameraView());
    resetSeatCameras(subjects, m_session.world()->cameraMarkers(),
                     m_session.world()->cameraRange());
    if (auto* imported = m_session.world()->imported()) {
        imported->resetCamera(subjects);
    }
    return true;
}

void PlayCameraChain::setViewOverride(const std::optional<WorldCamera>& camera) {
    m_viewOverride = camera;
}

void PlayCameraChain::watchOpponents(bool standPlaced) {
    CameraView view = cameraView();
    const WorldCamera camera = simulationCamera();
    Vec3 attention = bossCameraOn() ? m_session.bossCamera().attention() : m_follow.attention();
    if (const auto* imported = m_session.world()->imported()) {
        attention = imported->cameraAttention().value_or(attention);
        view.horizontalFov = imported->horizontalFov(view.horizontalFov);
    }
    if (m_session.switchCutscene().showing()) {
        attention = camera.position;
    }
    const auto volume = ViewVolume::of(camera, view.horizontalFov, view.aspect);
    if (auto* imported = m_session.world()->imported()) {
        imported->watch(volume);
    }
    if (soloViewActive() && !scriptedCamera()) {
        ViewSet views;
        for (usize i = 0; i < m_party.players.size(); ++i) {
            const s32 seat = m_party.players[i].actor.player();
            if (m_party.isDown(i) || seat < 0 || seat >= PlaySessionContext::kPlayerCount) {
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

void PlayCameraChain::advanceCameras(f32 seconds, const std::vector<CameraSubject>& subjects) {
    std::vector<CameraSubject> followed;
    for (usize i = 0; i < subjects.size(); ++i) {
        if (!m_party.isDown(i)) {
            followed.push_back(subjects[i]);
        }
    }
    if (const LevelInfo* level = m_session.world()->level();
        level != nullptr && level->bossCamera.has_value() && bossCameraOn()) {
        m_session.bossCamera().update(bossSubject(), followed.empty() ? subjects : followed,
                                      *level->bossCamera, cameraView(), seconds,
                                      m_session.world()->cameraMarkers());
    } else {
        m_follow.update(followed.empty() ? subjects : followed, m_session.world()->cameraMarkers(),
                        m_session.world()->cameraRange(), cameraView(), seconds);
    }
    if (m_session.soloCameras()) {
        followSeatCameras(subjects, seconds);
    }
    if (auto* imported = m_session.world()->imported()) {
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

std::optional<Vec3> PlayCameraChain::cursorAim(Vec2 cursor, const Vec3& position) const {
    return m_session.world() != nullptr && m_presentedClip
               ? cursorAimDirection(cursor, *m_presentedClip, position)
               : std::nullopt;
}

bool PlayCameraChain::scriptedCamera() const {
    return m_session.switchCutscene().showing() || m_travel.arrival.camera().active() ||
           m_session.welcome().camera().has_value() ||
           (m_travel.ceremonies.promotion().active() && !m_travel.importedScriptHolds()) ||
           m_travel.relicCeremonyOn();
}

bool PlayCameraChain::cameraContinuous() const {
    return !m_viewOverride && previousViewCamera().has_value() && !scriptedCamera() &&
           m_previousBossCamera == bossCameraOn();
}

const std::optional<WorldCamera>& PlayCameraChain::previousViewCamera() const {
    return soloViewActive() && !scriptedCamera() ? m_previousSeatView : m_previousCamera;
}

WorldCamera PlayCameraChain::viewCamera() const {
    return m_viewOverride.value_or(presentedCamera());
}

bool PlayCameraChain::soloViewActive() const {
    return m_session.soloCameras() && m_session.world() != nullptr &&
           m_session.world()->imported() == nullptr && !bossCameraOn();
}

const TowerCamera& PlayCameraChain::seatCamera(s32 seat) const {
    return m_seats.camera(seat);
}

WorldCamera PlayCameraChain::cameraOfSeat(s32 seat) const {
    const TowerCamera& own = seatCamera(seat);
    return m_session.shake().apply(own.camera(), own.attention());
}

WorldCamera PlayCameraChain::presentedCamera() const {
    if (soloViewActive() && !scriptedCamera()) {
        if (const s32 seat = m_seats.presented(m_party.players); seat >= 0) {
            return cameraOfSeat(seat);
        }
    }
    return simulationCamera();
}

WorldCamera PlayCameraChain::cameraFor(const PlayerActor& actor) const {
    const s32 seat = actor.player();
    if (soloViewActive() && !scriptedCamera() && seat >= 0 &&
        seat < PlaySessionContext::kPlayerCount) {
        return cameraOfSeat(seat);
    }
    return simulationCamera();
}

std::vector<f32> PlayCameraChain::movementYaws(f32 shared) const {
    std::vector<f32> yaws(m_party.players.size(), shared);
    if (!soloViewActive()) {
        return yaws;
    }
    for (usize i = 0; i < m_party.players.size(); ++i) {
        const s32 seat = m_party.players[i].actor.player();
        if (seat >= 0 && seat < PlaySessionContext::kPlayerCount) {
            yaws[i] = seatCamera(seat).yaw();
        }
    }
    return yaws;
}

u8 PlayCameraChain::arrowOwnSeats() const {
    if (soloViewActive() && !scriptedCamera()) {
        if (const s32 seat = m_seats.presented(m_party.players); seat >= 0) {
            return static_cast<u8>(1U << static_cast<u32>(seat));
        }
    }
    return m_session.localSeats();
}

PlayCameraChain::SeatCameraStates PlayCameraChain::seatCameraStates() const {
    return m_seats.states();
}

std::vector<CameraSubject> PlayCameraChain::partySubjects(const Vec3& displacement) const {
    std::vector<CameraSubject> subjects;
    subjects.reserve(m_party.players.size());
    for (const PlayerRuntime& runtime : m_party.players) {
        const auto& actor = runtime.actor;
        subjects.push_back({actor.position() + displacement, actor.followPoint() + displacement,
                            actor.height() * 0.5f});
    }
    return subjects;
}

void PlayCameraChain::resetSeatCameras(std::span<const CameraSubject> subjects,
                                       std::span<const WorldLocator> markers,
                                       const CameraRange& range) {
    m_seats.reset(m_party.players, subjects, markers, range, cameraView());
}

void PlayCameraChain::followSeatCameras(std::span<const CameraSubject> subjects, f32 seconds) {
    m_seats.follow(m_party.players, subjects, m_session.world()->cameraMarkers(),
                   m_session.world()->cameraRange(), cameraView(), seconds);
}

void PlayCameraChain::snapSeatCameras(std::span<const CameraSubject> subjects) {
    m_seats.snap(m_party.players, subjects, m_session.world()->cameraRange());
}

WorldCamera PlayCameraChain::simulationCamera() const {
    static constexpr std::array kChain{
        &PlayCameraChain::switchView,   &PlayCameraChain::arrivalView,
        &PlayCameraChain::welcomeView,  &PlayCameraChain::promotionView,
        &PlayCameraChain::ceremonyView, &PlayCameraChain::importedView,
        &PlayCameraChain::bossView};
    for (const auto handle : kChain) {
        if (const auto view = (this->*handle)()) {
            return *view;
        }
    }
    return m_session.shake().apply(m_follow.camera(), m_follow.attention());
}

std::optional<WorldCamera> PlayCameraChain::switchView() const {
    if (const auto& camera = m_session.switchCutscene().camera();
        m_session.switchCutscene().showing() && camera.has_value()) {
        return *camera;
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraChain::arrivalView() const {
    if (m_travel.arrival.camera().active()) {
        return m_travel.arrival.camera().camera();
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraChain::welcomeView() const {
    if (const auto cut = m_session.welcome().camera()) {
        return *cut;
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraChain::promotionView() const {
    if (const auto& promotion = m_travel.ceremonies.promotion().camera();
        promotion.has_value() && !m_travel.ceremoniesWaiting() &&
        m_travel.ceremonies.promotion().active() && !m_travel.relicsLead() &&
        !m_travel.importedScriptHolds()) {
        return *promotion;
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraChain::ceremonyView() const {
    if (const auto& ceremony = m_travel.ceremonies.relics().camera();
        ceremony.has_value() && m_travel.relicCeremonyOn()) {
        return *ceremony;
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraChain::importedView() const {
    if (m_session.world() != nullptr) {
        if (const auto* imported = m_session.world()->imported()) {
            if (const auto camera = imported->camera()) {
                const f32 distance =
                    std::max(1.0f, glm::distance(camera->position, m_follow.attention()));
                return m_session.shake().apply(*camera,
                                               camera->position + camera->forward() * distance);
            }
        }
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraChain::bossView() const {
    if (bossCameraOn()) {
        return m_session.shake().apply(m_session.bossCamera().camera(),
                                       m_session.bossCamera().attention());
    }
    return std::nullopt;
}

bool PlayCameraChain::bossCameraOn() const {
    const LevelInfo* level = m_session.world() != nullptr ? m_session.world()->level() : nullptr;
    return level != nullptr && level->bossCamera.has_value() &&
           (m_combat.opponents.bosses().present() || m_combat.bossSequence.fallen());
}

BossCameraSubject PlayCameraChain::bossSubject() const {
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

CameraView PlayCameraChain::cameraView() {
    return {};
}

Vec3 PlayCameraChain::limitStep(usize index, const Vec3& before, const Vec3& after) const {
    if (soloViewActive()) {
        return after;
    }

    const usize standing = m_party.standingCount();
    if (!bossCameraOn() && standing <= 1) {
        return after;
    }

    auto camera = bossCameraOn() ? m_session.bossCamera().camera()
                                 : m_follow.heldView(standing, m_session.world()->cameraMarkers(),
                                                     m_session.world()->cameraRange());
    auto attention = bossCameraOn() ? m_session.bossCamera().attention() : m_follow.attention();
    auto projection = cameraView();
    if (const auto* imported = m_session.world()->imported()) {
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

void PlayCameraChain::capture() {
    m_previousCamera = scriptedCamera() ? std::nullopt : std::optional{simulationCamera()};
    m_previousSeatView =
        soloViewActive() && !scriptedCamera() ? std::optional{presentedCamera()} : std::nullopt;
    m_previousBossCamera = bossCameraOn();
}

void PlayCameraChain::frameParty(std::span<const CameraSubject> subjects, LevelWorld& world) {
    m_follow.reset(subjects, world.cameraMarkers(), world.cameraRange(),
                   PlayCameraChain::cameraView());
    resetSeatCameras(subjects, world.cameraMarkers(), world.cameraRange());
    if (auto* imported = world.imported()) {
        imported->resetCamera(subjects);
    }
    if (const LevelInfo* level = world.level();
        level != nullptr && level->bossCamera.has_value() && bossCameraOn()) {
        m_session.bossCamera().reset(bossSubject(), subjects, *level->bossCamera,
                                     PlayCameraChain::cameraView(), world.cameraMarkers());
    }
}

void PlayCameraChain::followParty(std::span<const CameraSubject> subjects, f32 seconds) {
    m_follow.update(subjects, m_session.world()->cameraMarkers(), m_session.world()->cameraRange(),
                    cameraView(), seconds);
}
void PlayCameraChain::snapAttention(std::span<const CameraSubject> subjects) {
    m_follow.snapAttention(subjects, m_session.world()->cameraRange());
}
void PlayCameraChain::present(const Mat4& clip, const WorldCamera& view, f32 blend) {
    m_presentedClip = clip;
    m_presentedView = view;
    m_presentedWorldAlpha = blend;
}
void PlayCameraChain::clearPresentation() {
    m_presentedClip.reset();
    m_previousCamera.reset();
    m_previousSeatView.reset();
    m_seats.setViewSeat(-1);
}
PlayCameraChain::Memento PlayCameraChain::saveView() const {
    return {m_follow.localState(), m_previousCamera, seatCameraStates(), m_previousSeatView,
            m_previousBossCamera};
}
void PlayCameraChain::restoreView(const Memento& saved) {
    m_follow.restoreLocal(saved.camera);
    m_previousCamera = saved.previous;
    m_seats.restore(saved.seats);
    m_previousSeatView = saved.previousSeatView;
    m_previousBossCamera = saved.boss;
}
}
