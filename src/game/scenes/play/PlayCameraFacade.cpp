#include "game/scenes/play/PlayCameraFacade.h"

#include <algorithm>
#include <array>

#include "engine/core/Types.h"

#include "game/camera/CameraMovementLimit.h"
#include "game/players/CursorAim.h"

namespace gdl::game {
bool PlayCameraFacade::relocate(const Vec3& position) {
    if (m_level.world() == nullptr) {
        return false;
    }
    const auto subjects = m_party.relocate(position);
    if (subjects.empty()) {
        return false;
    }
    m_follow.reset(subjects, m_level.world()->cameraMarkers(), m_level.world()->cameraRange(),
                   cameraView());
    resetSeatCameras(subjects, m_level.world()->cameraMarkers(), m_level.world()->cameraRange());
    if (auto* imported = m_level.world()->imported()) {
        imported->resetCamera(subjects);
    }
    return true;
}

void PlayCameraFacade::setViewOverride(const std::optional<WorldCamera>& camera) {
    m_viewOverride = camera;
}

void PlayCameraFacade::watchOpponents(bool standPlaced) {
    CameraView view = cameraView();
    const WorldCamera camera = simulationCamera();
    Vec3 attention = bossCameraOn() ? m_bossCamera.attention() : m_follow.attention();
    if (const auto* imported = m_level.world()->imported()) {
        attention = imported->cameraAttention().value_or(attention);
        view.horizontalFov = imported->horizontalFov(view.horizontalFov);
    }
    if (m_travel.switchCutscene().showing()) {
        attention = camera.position;
    }
    const auto volume = ViewVolume::of(camera, view.horizontalFov, view.aspect);
    if (auto* imported = m_level.world()->imported()) {
        imported->watch(volume);
    }
    if (soloViewActive() && !scriptedCamera()) {
        ViewSet views;
        for (usize i = 0; i < m_party.size(); ++i) {
            const s32 seat = m_party.member(i).actor.player();
            if (m_party.isDown(i) || seat < 0 || seat >= PlayLevelContext::kPlayerCount) {
                continue;
            }
            views.add(ViewVolume::of(cameraOfSeat(seat), view.horizontalFov, view.aspect),
                      seatCamera(seat).attention());
        }
        if (views.count > 0) {
            m_combat.opponents().watch(views, standPlaced);
            return;
        }
    }
    m_combat.opponents().watch(volume, attention, standPlaced);
}

void PlayCameraFacade::advanceCameras(f32 seconds, const std::vector<CameraSubject>& subjects) {
    std::vector<CameraSubject> followed;
    for (usize i = 0; i < subjects.size(); ++i) {
        if (!m_party.isDown(i)) {
            followed.push_back(subjects[i]);
        }
    }
    if (const LevelInfo* level = m_level.world()->level();
        level != nullptr && level->bossCamera.has_value() && bossCameraOn()) {
        m_bossCamera.update(bossSubject(), followed.empty() ? subjects : followed,
                            *level->bossCamera, cameraView(), seconds,
                            m_level.world()->cameraMarkers());
    } else {
        m_follow.update(followed.empty() ? subjects : followed, m_level.world()->cameraMarkers(),
                        m_level.world()->cameraRange(), cameraView(), seconds);
    }
    if (m_soloCameras) {
        followSeatCameras(subjects, seconds);
    }
    if (auto* imported = m_level.world()->imported()) {
        const auto& boss = m_combat.bosses();
        const auto view = boss.view();
        if (view.alive && boss.position()) {
            imported->trackBoss(bossSubject());
        } else if (view.awake) {
            imported->trackBoss(std::nullopt);
        }
        imported->followCamera(followed.empty() ? subjects : followed, seconds);
    }
}

std::optional<Vec3> PlayCameraFacade::cursorAim(Vec2 cursor, const Vec3& position) const {
    return m_level.world() != nullptr && m_presentedClip
               ? cursorAimDirection(cursor, *m_presentedClip, position)
               : std::nullopt;
}

bool PlayCameraFacade::scriptedCamera() const {
    return m_travel.switchCutscene().showing() || m_travel.arrival().camera().active() ||
           m_travel.welcome().camera().has_value() ||
           (m_travel.promotion().active() && !m_travel.importedScriptHolds()) ||
           m_travel.relicCeremonyOn();
}

bool PlayCameraFacade::cameraContinuous() const {
    return !m_viewOverride && previousViewCamera().has_value() && !scriptedCamera() &&
           m_previousBossCamera == bossCameraOn();
}

const std::optional<WorldCamera>& PlayCameraFacade::previousViewCamera() const {
    return soloViewActive() && !scriptedCamera() ? m_previousSeatView : m_previousCamera;
}

WorldCamera PlayCameraFacade::viewCamera() const {
    return m_viewOverride.value_or(presentedCamera());
}

bool PlayCameraFacade::soloViewActive() const {
    return m_soloCameras && m_level.world() != nullptr && m_level.world()->imported() == nullptr &&
           !bossCameraOn();
}

const TowerCamera& PlayCameraFacade::seatCamera(s32 seat) const {
    return m_seats.camera(seat);
}

WorldCamera PlayCameraFacade::cameraOfSeat(s32 seat) const {
    const TowerCamera& own = seatCamera(seat);
    return m_combat.shake().apply(own.camera(), own.attention());
}

WorldCamera PlayCameraFacade::presentedCamera() const {
    if (soloViewActive() && !scriptedCamera()) {
        if (const s32 seat = m_seats.presented(m_party.members()); seat >= 0) {
            return cameraOfSeat(seat);
        }
    }
    return simulationCamera();
}

WorldCamera PlayCameraFacade::cameraFor(const PlayerActor& actor) const {
    const s32 seat = actor.player();
    if (soloViewActive() && !scriptedCamera() && seat >= 0 &&
        seat < PlayLevelContext::kPlayerCount) {
        return cameraOfSeat(seat);
    }
    return simulationCamera();
}

std::vector<f32> PlayCameraFacade::movementYaws(f32 shared) const {
    std::vector<f32> yaws(m_party.size(), shared);
    if (!soloViewActive()) {
        return yaws;
    }
    for (usize i = 0; i < m_party.size(); ++i) {
        const s32 seat = m_party.member(i).actor.player();
        if (seat >= 0 && seat < PlayLevelContext::kPlayerCount) {
            yaws[i] = seatCamera(seat).yaw();
        }
    }
    return yaws;
}

u8 PlayCameraFacade::arrowOwnSeats() const {
    if (soloViewActive() && !scriptedCamera()) {
        if (const s32 seat = m_seats.presented(m_party.members()); seat >= 0) {
            return static_cast<u8>(1U << static_cast<u32>(seat));
        }
    }
    return m_party.localSeats();
}

PlayCameraFacade::SeatCameraStates PlayCameraFacade::seatCameraStates() const {
    return m_seats.states();
}

std::vector<CameraSubject> PlayCameraFacade::partySubjects(const Vec3& displacement) const {
    std::vector<CameraSubject> subjects;
    subjects.reserve(m_party.size());
    for (const PlayerRuntime& runtime : m_party.members()) {
        const auto& actor = runtime.actor;
        subjects.push_back({actor.position() + displacement, actor.followPoint() + displacement,
                            actor.height() * 0.5f});
    }
    return subjects;
}

void PlayCameraFacade::resetSeatCameras(std::span<const CameraSubject> subjects,
                                        std::span<const WorldLocator> markers,
                                        const CameraRange& range) {
    m_seats.reset(m_party.members(), subjects, markers, range, cameraView());
}

void PlayCameraFacade::followSeatCameras(std::span<const CameraSubject> subjects, f32 seconds) {
    m_seats.follow(m_party.members(), subjects, m_level.world()->cameraMarkers(),
                   m_level.world()->cameraRange(), cameraView(), seconds);
}

void PlayCameraFacade::snapSeatCameras(std::span<const CameraSubject> subjects) {
    m_seats.snap(m_party.members(), subjects, m_level.world()->cameraRange());
}

WorldCamera PlayCameraFacade::simulationCamera() const {
    static constexpr std::array kChain{
        &PlayCameraFacade::switchView,   &PlayCameraFacade::arrivalView,
        &PlayCameraFacade::welcomeView,  &PlayCameraFacade::promotionView,
        &PlayCameraFacade::ceremonyView, &PlayCameraFacade::importedView,
        &PlayCameraFacade::bossView};
    for (const auto handle : kChain) {
        if (const auto view = (this->*handle)()) {
            return *view;
        }
    }
    return m_combat.shake().apply(m_follow.camera(), m_follow.attention());
}

std::optional<WorldCamera> PlayCameraFacade::switchView() const {
    if (const auto& camera = m_travel.switchCutscene().camera();
        m_travel.switchCutscene().showing() && camera.has_value()) {
        return camera;
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraFacade::arrivalView() const {
    if (m_travel.arrival().camera().active()) {
        return m_travel.arrival().camera().camera();
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraFacade::welcomeView() const {
    return m_travel.welcome().camera();
}

std::optional<WorldCamera> PlayCameraFacade::promotionView() const {
    if (const auto& promotion = m_travel.promotion().camera();
        promotion.has_value() && !m_travel.ceremoniesWaiting() && m_travel.promotion().active() &&
        !m_travel.relicsLead() && !m_travel.importedScriptHolds()) {
        return promotion;
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraFacade::ceremonyView() const {
    if (const auto& ceremony = m_travel.relics().camera();
        ceremony.has_value() && m_travel.relicCeremonyOn()) {
        return ceremony;
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraFacade::importedView() const {
    if (m_level.world() != nullptr) {
        if (const auto* imported = m_level.world()->imported()) {
            if (const auto camera = imported->camera()) {
                const f32 distance =
                    std::max(1.0f, glm::distance(camera->position, m_follow.attention()));
                return m_combat.shake().apply(*camera,
                                              camera->position + camera->forward() * distance);
            }
        }
    }
    return std::nullopt;
}

std::optional<WorldCamera> PlayCameraFacade::bossView() const {
    if (bossCameraOn()) {
        return m_combat.shake().apply(m_bossCamera.camera(), m_bossCamera.attention());
    }
    return std::nullopt;
}

bool PlayCameraFacade::bossCameraOn() const {
    const LevelInfo* level = m_level.world() != nullptr ? m_level.world()->level() : nullptr;
    return level != nullptr && level->bossCamera.has_value() &&
           (m_combat.bosses().present() || m_combat.bossSequence().fallen());
}

BossCameraSubject PlayCameraFacade::bossSubject() const {
    BossCameraSubject subject;
    if (m_combat.bossSequence().victory().state().running()) {
        return m_combat.bossSequence().victorySubject();
    }
    if (!m_combat.bosses().present() && m_combat.bossSequence().fallen()) {
        return m_combat.bossSequence().restSubject();
    }
    if (const Vec3* at = m_combat.bosses().position(); at != nullptr) {
        subject.position = *at;
    }
    subject.facing = m_combat.bosses().facing();
    subject.radius = m_combat.bosses().radius();
    subject.height = m_combat.bosses().height();
    subject.attentionOffset = m_combat.bosses().cameraOffset();
    subject.baseAttention = m_combat.bosses().spawnRoot();

    subject.engaged = m_combat.bosses().view().engaged;
    return subject;
}

CameraView PlayCameraFacade::cameraView() {
    return {};
}

Vec3 PlayCameraFacade::limitStep(usize index, const Vec3& before, const Vec3& after) const {
    if (soloViewActive()) {
        return after;
    }

    const usize standing = m_party.standingCount();
    if (!bossCameraOn() && standing <= 1) {
        return after;
    }

    auto camera = bossCameraOn() ? m_bossCamera.camera()
                                 : m_follow.heldView(standing, m_level.world()->cameraMarkers(),
                                                     m_level.world()->cameraRange());
    auto attention = bossCameraOn() ? m_bossCamera.attention() : m_follow.attention();
    auto projection = cameraView();
    if (const auto* imported = m_level.world()->imported()) {
        projection.horizontalFov = imported->horizontalFov(projection.horizontalFov);
        if (const auto native = imported->camera()) {
            camera = *native;

            attention = imported->cameraAttention().value_or(attention);
        }
    }
    const auto& actor = m_party.member(index).actor;
    return CameraMovementLimit::constrain(before, after, attention, camera, projection,
                                          actor.followPoint() - actor.position());
}

void PlayCameraFacade::capture() {
    m_previousCamera = scriptedCamera() ? std::nullopt : std::optional{simulationCamera()};
    m_previousSeatView =
        soloViewActive() && !scriptedCamera() ? std::optional{presentedCamera()} : std::nullopt;
    m_previousBossCamera = bossCameraOn();
}

void PlayCameraFacade::frameParty(std::span<const CameraSubject> subjects, LevelWorld& world) {
    m_follow.reset(subjects, world.cameraMarkers(), world.cameraRange(),
                   PlayCameraFacade::cameraView());
    resetSeatCameras(subjects, world.cameraMarkers(), world.cameraRange());
    if (auto* imported = world.imported()) {
        imported->resetCamera(subjects);
    }
    if (const LevelInfo* level = world.level();
        level != nullptr && level->bossCamera.has_value() && bossCameraOn()) {
        m_bossCamera.reset(bossSubject(), subjects, *level->bossCamera,
                           PlayCameraFacade::cameraView(), world.cameraMarkers());
    }
}

void PlayCameraFacade::followParty(std::span<const CameraSubject> subjects, f32 seconds) {
    m_follow.update(subjects, m_level.world()->cameraMarkers(), m_level.world()->cameraRange(),
                    cameraView(), seconds);
}
void PlayCameraFacade::snapAttention(std::span<const CameraSubject> subjects) {
    m_follow.snapAttention(subjects, m_level.world()->cameraRange());
}
void PlayCameraFacade::present(const Mat4& clip, const WorldCamera& view, f32 blend) {
    m_presentedClip = clip;
    m_presentedView = view;
    m_presentedWorldAlpha = blend;
}
void PlayCameraFacade::clearPresentation() {
    m_presentedClip.reset();
    m_previousCamera.reset();
    m_previousSeatView.reset();
    m_seats.setViewSeat(-1);
}
PlayCameraFacade::HistoryRecord PlayCameraFacade::saveView() const {
    return {m_follow.localState(), m_previousCamera, seatCameraStates(), m_previousSeatView,
            m_previousBossCamera};
}
void PlayCameraFacade::restoreView(const HistoryRecord& saved) {
    m_follow.restoreLocal(saved.camera);
    m_previousCamera = saved.previous;
    m_seats.restore(saved.seats);
    m_previousSeatView = saved.previousSeatView;
    m_previousBossCamera = saved.boss;
}
void PlayCameraFacade::saveControl(PlayControlState& out) const {
    out.bossCamera = m_bossCamera;
    out.soloCameras = m_soloCameras;
}
void PlayCameraFacade::restoreControl(const PlayControlState& in) {
    m_bossCamera = in.bossCamera;
    m_soloCameras = in.soloCameras;
}
}
