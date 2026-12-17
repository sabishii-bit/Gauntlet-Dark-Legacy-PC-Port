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
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayCameraChain {
public:
    PlayCameraChain(PlaySessionContext& sessionRef, PlayPartyFacade& partyRef,
                    PlayCombatFacade& combatRef, PlayTravelFacade& travelRef)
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

    struct Memento {
        TowerCamera::State camera;
        std::optional<WorldCamera> previous;
        SeatCameraStates seats{};
        std::optional<WorldCamera> previousSeatView;
        bool boss = false;
    };
    Memento saveView() const;
    void restoreView(const Memento& saved);
    void clearPresentation();
    void setViewSeat(s32 seat) { m_seats.setViewSeat(seat); }
    s32 viewSeat() const { return m_seats.viewSeat(); }
    const TowerCamera& sharedCamera() const { return m_follow; }
    bool overridden() const { return m_viewOverride.has_value(); }
    void present(const Mat4& clip, const WorldCamera& view, f32 blend);
    const std::optional<Mat4>& presentedClip() const { return m_presentedClip; }
    const WorldCamera& presentedView() const { return m_presentedView; }
    f32 presentedWorldAlpha() const { return m_presentedWorldAlpha; }
    void frameParty(std::span<const CameraSubject> subjects, LevelWorld& world);
    void followParty(std::span<const CameraSubject> subjects, f32 seconds);
    void snapAttention(std::span<const CameraSubject> subjects);

private:
    std::optional<WorldCamera> switchView() const;
    std::optional<WorldCamera> arrivalView() const;
    std::optional<WorldCamera> welcomeView() const;
    std::optional<WorldCamera> promotionView() const;
    std::optional<WorldCamera> ceremonyView() const;
    std::optional<WorldCamera> importedView() const;
    std::optional<WorldCamera> bossView() const;
    TowerCamera m_follow;
    SeatCameras m_seats;
    std::optional<Mat4> m_presentedClip;
    WorldCamera m_presentedView;
    f32 m_presentedWorldAlpha = -1;
    std::optional<WorldCamera> m_previousCamera;
    std::optional<WorldCamera> m_previousSeatView;
    std::optional<WorldCamera> m_viewOverride;
    bool m_previousBossCamera = false;

    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayTravelFacade& m_travel;

    WorldCamera cameraOfSeat(s32 seat) const;
};
}
