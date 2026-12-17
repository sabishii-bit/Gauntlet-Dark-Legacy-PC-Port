#pragma once

#include "game/characters/Party.h"
#include "game/netplay/OnlineSession.h"
#include "game/rollback/SessionInputs.h"

namespace gdl::game {
/** Bridges the local select screen to the immutable online bootstrap. Device IDs,
 * room seats and disk slots remain separate: only this machine's choices retain
 * disk slots and unselected class history. This object never reads/writes saves. */
class OnlineParty {
public:
    bool select(OnlineSession& session, std::span<const PartyMember> local);
    /** Initial acknowledged party with this machine's local save ownership.
     * Native online play constructs a canonical party for shared simulation;
     * local disk slots and unselected class history never enter that state. */
    std::optional<std::vector<PartyMember>> members(const OnlineSession& session) const;
    /** Reorder physical devices into the compact local-seat order the rollback driver
     * expects. Unselected local devices can never drive remote room seats. */
    std::optional<SessionInputs::Frame> inputs(const OnlineSession& session,
                                               const SessionInputs::Frame& devices) const;
    /** Resolve a locally owned room seat back to its physical input device. */
    std::optional<s32> device(const OnlineSession& session, u8 seat) const;
    /** Apply selected-class progress from an authenticated campaign boundary.
     * The native adapter first checks it against its locally computed result;
     * local slot/name/history ownership is never taken from the network. */
    bool checkpoint(const OnlineSession& session, const MatchParty& profiles);
    /** As checkpoint, for one locally owned room seat alone: a trade the room agreed. */
    bool checkpointSeat(const OnlineSession& session, u8 seat, const CharacterProfile& profile);
    std::span<PartyMember> localMembers() { return m_local; }
    void clear() {
        m_local.clear();
        m_session = nullptr;
    }

private:
    bool matches(const OnlineSession& session) const;
    bool admitted(const OnlineSession& session) const;
    static bool sameCharacter(const CharacterProfile& profile, const CharacterSave& save);
    static void keep(PartyMember& member, const CharacterProfile& profile);
    const OnlineSession* m_session = nullptr; // identity only; never dereferenced
    std::vector<PartyMember> m_local;
};
} // namespace gdl::game
