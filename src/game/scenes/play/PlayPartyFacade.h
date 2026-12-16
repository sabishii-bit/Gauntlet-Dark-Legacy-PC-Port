#pragma once
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include "engine/core/Types.h"

#include "game/characters/ClassData.h"
#include "game/characters/LevelResults.h"
#include "game/characters/Party.h"
#include "game/level/ExitPortals.h"
#include "game/party/PartyMotion.h"
#include "game/party/PlayerRuntime.h"
#include "game/players/PlayerAnimator.h"
#include "game/players/TurboMeter.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlaySessionState.h"

namespace gdl::game {
class PlayPartyFacade {
public:
    explicit PlayPartyFacade(PlaySessionState& sessionRef) : m_session(sessionRef) {}

    bool isDown(usize index) const {
        return index < players.size() && players[index].life != PlayerLife::Standing;
    }
    const PlayerRuntime* runtime(s32 seat) const {
        for (const auto& member : players) {
            if (member.actor.player() == seat) {
                return &member;
            }
        }
        return nullptr;
    }
    void spawnParty(std::span<const PartyMember> party, const PlayOptions& options);
    std::optional<std::filesystem::path> seatFigureDirectory(s32 seat) const;
    bool weaponHeld(s32 player) const;
    bool fallen(s32 player) const;
    const TurboMeter* turboMeter(s32 player) const;
    void awardExperience(s32 player, s32 amount, bool kill = true);
    CharacterSave* liveSave(s32 player);
    void restat(s32 player);
    std::vector<LevelResults> levelResults() const;
    std::vector<PartyMember> party() const;
    std::vector<PartyMember> abandonedParty(std::span<const PartyMember> party) const;
    std::vector<PortalVisitor> portalVisitors(const SessionInputs::Frame* inputs = nullptr) const;
    void setSaveSlot(s32 player, std::optional<usize> slot);
    PlayOptions reentry() const;
    const PlayerActor* actor(s32 player) const;
    const PlayerAnimator* animator(s32 player) const;
    s32 familiarTier(s32 player) const;
    usize standingCount() const;

    ClassDataSet classes;
    std::vector<PlayerRuntime> players;

private:
    PlaySessionState& m_session;
};
}
