#pragma once
#include <string_view>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/enemies/BossEncounterHost.h"
#include "game/enemies/OpponentHost.h"
#include "game/level/FixtureHost.h"
#include "game/party/AttackHost.h"
#include "game/party/PlayerPowerups.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayEncounterMediator final : public FixtureHost,
                                    public AttackHost,
                                    public OpponentHost,
                                    public BossEncounterHost {
public:
    ~PlayEncounterMediator() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(PlayEncounterMediator);
    PlayEncounterMediator(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                          PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                          PlayTravelFacade& travelRef, PlayCameraChain& camerasRef,
                          PlayOutputJournal& outputRef, PlayHudFacade& hudLayerRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_travel(travelRef), m_cameras(camerasRef), m_output(outputRef), m_hudLayer(hudLayerRef) {
    }

    PlayerPowerups::Clock powerupClock(bool held) const;
    void praiseStreaks(f32 seconds);
    PlayerAttacks::Targets attackTargets();
    void blast(const Vec3& position, f32 radius, f32 damage);
    void holdHealthToLimit();
    void advanceCombat(s32 ticks, f32 seconds, bool held);
    void hurtPlayer(s32 player, f32 damage, HurtKind kind);
    void answerTowerPrompts(const SessionInputs::Frame& inputs);
    void hurt(usize index, f32 damage, HurtKind kind, HurtSource source,
              const PlayerImpact& impact = {}, bool armorAbsorbed = false);
    bool kill(s32 player);
    void sayWithName(usize index, std::string_view line, f32 wait);
    void settleOpponentRewards();

    std::vector<s32> opponentFloors() const;
    void blastOpponents(const Vec3& position, f32 radius, f32 damage, std::vector<s32>& reached,
                        u32 flags) override;

    void advanceProjectiles(f32 seconds);

private:
    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayTravelFacade& m_travel;
    PlayCameraChain& m_cameras;
    PlayOutputJournal& m_output;
    PlayHudFacade& m_hudLayer;
    static constexpr s32 kLevelUpHealth = 100;
    void updateFixtures(s32 ticks, f32 seconds);
    void settleBlasts() override;
    void updateLevels() override;
    void updateVictory(s32 ticks, f32 seconds);
    void updateEnemies(s32 ticks, f32 seconds);
    PlayerHealth::Events healthEvents(usize index, PlayerRuntime& runtime);
    void updateHazardSurfaces(f32 seconds);
    void advanceOpponents(s32 ticks, f32 seconds);
    void hurtMember(usize member, f32 damage, HurtKind kind, bool directed,
                    const PlayerImpact& impact) override;
    bool lesson(s32 id, usize member) override;
    void card(s32 seat, std::string_view name) override;
    bool releaseEnemy(s32 record, const Vec3& position, s32 count) override;
    void shatterPotion(s32 kind, const Vec3& position) override;
    void hurtByAttack(usize member, f32 damage, HurtKind kind, const PlayerImpact& impact) override;
    void meleeHit(s32 seat) override;
    void blastScenery(const PickupBlastReach& reach, std::vector<s32>& reached) override;
    void award(s32 player, s32 amount, bool kill) override;
    void destroyedGenerator(s32 player) override;
    void shake() override;
    void legend(const LegendEvent& event) override;
    void advanceLegend(f32 seconds) override;
    void spew(const CombatSpew& spew) override;
    void fallen(const Vec3& where) override;
    void advanceVictory(s32 ticks, f32 seconds) override;
    std::vector<Mat4> arenaAnchors() const override;
    std::vector<CombatArenaTarget> arenaTargets() const override;
    void activateArena(const CombatArenaActivation& activation) override;
};
}
