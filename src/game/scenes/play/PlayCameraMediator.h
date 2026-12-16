#pragma once
#include <optional>
#include <span>
#include <vector>

#include "engine/core/Types.h"
#include "engine/world/WorldCamera.h"

#include "game/camera/TowerCamera.h"
#include "game/scenes/SeatCameras.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::game {
class PlayCameraMediator {
public:
    PlayCameraMediator(PlaySessionState& sessionRef, PlayPartyFacade& partyRef,
                       PlayCombatFacade& combatRef, PlayTravelState& travelRef)
        : m_session(sessionRef), m_party(partyRef), m_combat(combatRef), m_travel(travelRef) {}

    using SeatCameraStates = SeatCameras::States;
    static_assert(SeatCameras::kSeats == PlayOptions::kSeats);
    bool relocate(const Vec3& position);
    void setViewOverride(const std::optional<WorldCamera>& camera);
    void watchOpponents(bool standPlaced = true);
    void advanceCameras(f32 seconds, const std::vector<CameraSubject>& subjects);
    std::optional<Vec3> cursorAim(Vec2 cursor, const Vec3& position) const;
    bool scriptedCamera() const;
    bool cameraContinuous() const;
    const std::optional<WorldCamera>& previousViewCamera() const;
    WorldCamera viewCamera() const;
    bool soloViewActive() const;
    const TowerCamera& seatCamera(s32 seat) const;
    WorldCamera presentedCamera() const;
    WorldCamera cameraFor(const PlayerActor& actor) const;
    std::vector<f32> movementYaws(f32 shared) const;
    u8 arrowOwnSeats() const;
    SeatCameraStates seatCameraStates() const;
    std::vector<CameraSubject> partySubjects(const Vec3& displacement) const;
    void resetSeatCameras(std::span<const CameraSubject> subjects,
                          std::span<const WorldLocator> markers, const CameraRange& range);
    void followSeatCameras(std::span<const CameraSubject> subjects, f32 seconds);
    void snapSeatCameras(std::span<const CameraSubject> subjects);
    WorldCamera simulationCamera() const;
    bool bossCameraOn() const;
    BossCameraSubject bossSubject() const;
    static CameraView cameraView();
    Vec3 limitStep(usize index, const Vec3& before, const Vec3& after) const;
    void capture();

    TowerCamera follow;
    SeatCameras seats;
    std::optional<Mat4> presentedClip;
    WorldCamera presentedView;
    f32 presentedWorldAlpha = -1;
    std::optional<WorldCamera> previousCamera;
    std::optional<WorldCamera> previousSeatView;
    std::optional<WorldCamera> viewOverride;
    bool previousBossCamera = false;

private:
    PlaySessionState& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayTravelState& m_travel;

    WorldCamera cameraOfSeat(s32 seat) const;
};
}
