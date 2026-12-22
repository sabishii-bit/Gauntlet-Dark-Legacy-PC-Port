#pragma once
#include <optional>
#include <span>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/world/WorldCamera.h"

#include "game/camera/TowerCamera.h"
#include "game/scenes/SeatCameras.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayCameraFacade {
public:
    void connectLevel(LevelWorld* world) { m_world = world; }
    PlayCameraFacade(PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                     PlayTravelFacade& travelRef)
        : m_party(partyRef), m_combat(combatRef), m_travel(travelRef) {}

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
    WorldCamera presentedCamera() const;
    WorldCamera cameraFor(const PlayerActor& actor) const;
    std::vector<f32> movementYaws(f32 shared) const;
    u8 arrowOwnSeats() const;
    std::vector<CameraSubject> partySubjects(const Vec3& displacement) const;
    void followSeatCameras(std::span<const CameraSubject> subjects, f32 seconds);
    void snapSeatCameras(std::span<const CameraSubject> subjects);
    WorldCamera simulationCamera() const;
    bool bossCameraOn() const;
    BossCameraSubject bossSubject() const;
    static CameraView cameraView();
    CameraView worldView() const;
    Vec3 limitStep(usize index, const Vec3& before, const Vec3& after) const;
    void capture();

    struct HistoryRecord {
        TowerCamera::State camera;
        std::optional<WorldCamera> previous;
        SeatCameraStates seats{};
        std::optional<WorldCamera> previousSeatView;
        bool boss = false;
        void appendFollow(NativeStateDigest& digest) const { digest.value(camera); }
        void appendPresentation(NativeStateDigest& digest) const {
            digest.values(previous, seats, boss);
        }
    };
    HistoryRecord saveView() const;
    void restoreView(const HistoryRecord& saved);
    void clearPresentation();
    void setViewSeat(s32 seat) { m_seats.setViewSeat(seat); }
    void admit(s32 seat, s32 anchor) {
        if (soloCameras()) {
            auto states = m_seats.states();
            states[static_cast<usize>(seat)] = states[static_cast<usize>(anchor)];
            m_seats.restore(states);
        }
    }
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

    const BossCamera& bossCamera() const { return m_bossCamera; }
    bool soloCameras() const { return m_soloCameras; }
    void setSoloCameras(bool solo) { m_soloCameras = solo; }

    void saveControl(PlayControlState& out) const;
    void restoreControl(const PlayControlState& in);

private:
    void resetSeatCameras(std::span<const CameraSubject> subjects,
                          std::span<const WorldLocator> markers, const CameraRange& range);
    SeatCameraStates seatCameraStates() const;
    bool soloViewActive() const;
    const TowerCamera& seatCamera(s32 seat) const;
    LevelWorld* m_world = nullptr;
    BossCamera m_bossCamera;
    bool m_soloCameras = false;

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

    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayTravelFacade& m_travel;

    WorldCamera cameraOfSeat(s32 seat) const;
};
}
