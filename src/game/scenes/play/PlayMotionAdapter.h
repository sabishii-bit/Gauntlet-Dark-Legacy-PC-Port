#pragma once
#include <optional>
#include <span>
#include <vector>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/party/PartyMotion.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::game {
class PlayMotionAdapter final : public PartyMotion::Level {
public:
    ~PlayMotionAdapter() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(PlayMotionAdapter);
    PlayMotionAdapter(LevelSoundscape& audioRef, PlaySessionState& sessionRef,
                      PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                      PlayDialogueMediator& dialogueRef, PlayTravelState& travelRef,
                      PlayCameraMediator& camerasRef, PlayHudFacade& hudLayerRef,
                      PlayEncounterMediator& encounterRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef),
          m_hudLayer(hudLayerRef), m_encounter(encounterRef) {}

    std::vector<CameraSubject> advancePartyMotion(s32 ticks, f32 seconds,
                                                  const SessionInputs::Frame& inputs, bool held);
    bool waitInTower(s32 player);
    std::vector<CameraSubject> stepParty(std::span<const PlayInput> inputs, bool held,
                                         std::span<const f32> yaws, s32 ticks, f32 seconds);
    void perform(usize i, PartyMotion::Action action) override;
    void updateTransporters(s32 ticks, f32 seconds, bool held);

private:
    LevelSoundscape& m_audio;
    PlaySessionState& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelState& m_travel;
    PlayCameraMediator& m_cameras;
    PlayHudFacade& m_hudLayer;
    PlayEncounterMediator& m_encounter;

    void launchWeapon(usize index, const Vec3& direction, f32 scale, bool spreads);
    std::optional<Vec3> assistedAim(usize index, const Vec3& direction) const;
    void stepSelector(usize i, const SelectorInput& input, s32 elapsed) override;
    void advanceTurbo(usize i, s32 elapsed, f32 duration) override;
    void thrownImpact(usize i, f32 damage) override;
    std::optional<Vec3> aim(usize i) const override;
    Vec3 limitMovement(usize index, const Vec3& before, const Vec3& after) const override;
    PlayerDeed attackDeed(usize i, bool strong, bool moved, const Vec3& facing) const override;
    PlayerDeed automaticMeleeDeed(usize i, const Vec3& facing) const override;
    std::optional<MeleeSense> meleeSense(usize i, bool held, const Vec3& facing) const override;
    std::optional<Vec3> deathContact(usize i, f32 startYaw) const override;
    std::optional<Vec3> grabDeath(usize i, s32 ticks, bool allowed, f32 startYaw) override;
    bool chainsHeldMelee() const override;
    Vec3 itemStep(usize i, const Vec3& from, const Vec3& to) const override;
    CreatureStep resolveMovement(usize i, const Vec3& from, const Vec3& to,
                                 bool walled) const override;
    std::optional<Vec3> startPoint() const override;
    ComboImpact comboImpact(usize flier, usize thrower, f32 blow, const Vec3& from,
                            const Vec3& to) override;
    bool flying(usize i) const override;
    bool bearsLegend(usize i) const override;
    PartyMotion::Restraint restraint(usize i) const override;
    bool autoAttacks(usize i) const;
    bool riteRestrains() const;
};
}
