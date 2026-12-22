#include "game/netplay/OnlineParty.h"

#include <algorithm>
#include <set>

namespace gdl::game {
bool OnlineParty::select(OnlineSession& session, std::span<const PartyMember> local) {
    if (local.empty() || local.size() > InputCommand::kSeats) {
        return false;
    }
    std::vector<PartyMember> choices(local.begin(), local.end());
    std::ranges::sort(choices, {}, &PartyMember::player);
    std::set<s32> devices;
    std::set<usize> slots;
    std::vector<CharacterProfile> profiles;
    for (const auto& choice : choices) {
        if (choice.player < 0 || choice.player >= static_cast<s32>(InputCommand::kSeats) ||
            !devices.insert(choice.player).second ||
            (choice.slot && !slots.insert(*choice.slot).second)) {
            return false;
        }
        const auto profile = CharacterProfile::capture(choice.save);
        if (!profile) {
            return false;
        }
        profiles.push_back(*profile);
    }
    if (!session.select(profiles)) {
        return false;
    }
    m_local = std::move(choices);
    m_session = &session;
    return true;
}
bool OnlineParty::admitted(const OnlineSession& session) const {
    const auto& match = session.match();
    if (m_session != &session || session.phase() != OnlineSession::Phase::Active ||
        match.phase() == MatchSession::Phase::Stopped || match.localPeer() == 0 ||
        m_local.empty() || m_local.size() != session.seats().size() ||
        m_local.size() != session.selections().size()) {
        return false;
    }
    const auto owners = match.activeOwners();
    if (MatchContext::seatsOf(owners, match.localPeer()).count() != m_local.size()) {
        return false;
    }
    for (usize local = 0; local < m_local.size(); ++local) {
        const auto seat = session.seats()[local];
        const auto& member = m_local[local];
        const auto& original = session.selections()[local];
        if (seat >= owners.size() || owners[seat] != match.localPeer() || member.player < 0 ||
            member.player >= static_cast<s32>(InputCommand::kSeats) ||
            (local != 0 && m_local[local - 1].player >= member.player) ||
            original.name != member.save.name || original.character != member.save.character ||
            original.color != member.save.color) {
            return false;
        }
    }
    return true;
}
std::optional<std::vector<PartyMember>> OnlineParty::members(const OnlineSession& session) const {
    if (!admitted(session)) {
        return std::nullopt;
    }
    const auto owners = session.match().activeOwners();
    const auto* profiles = session.match().travelParty();
    if (!profiles) {
        profiles = session.party();
    }
    if (!profiles) {
        return std::nullopt;
    }
    std::vector<PartyMember> result;
    for (usize seat = 0; seat < owners.size(); ++seat) {
        if (owners[seat] == 0) {
            continue;
        }
        const auto& profile = (*profiles)[seat];
        if (!profile) {
            return std::nullopt;
        }
        PartyMember member;
        member.player = static_cast<s32>(seat);
        const auto own = std::ranges::find(session.seats(), seat);
        if (own != session.seats().end()) {
            const auto local = static_cast<usize>(own - session.seats().begin());
            if (!sameCharacter(*profile, m_local[local].save)) {
                return std::nullopt;
            }
            member.save = m_local[local].save;
            member.slot = m_local[local].slot;
        } else {
            member.save = profile->gameplayCopy();
        }
        result.push_back(std::move(member));
    }
    return result;
}
std::optional<SessionInputs::Frame> OnlineParty::inputs(const OnlineSession& session,
                                                        const SessionInputs::Frame& devices) const {
    if (!admitted(session)) {
        return std::nullopt;
    }
    SessionInputs::Frame frame;
    for (usize local = 0; local < m_local.size(); ++local) {
        frame[local] = devices[static_cast<usize>(m_local[local].player)];
    }
    return frame;
}
std::optional<s32> OnlineParty::device(const OnlineSession& session, u8 seat) const {
    if (!admitted(session)) {
        return std::nullopt;
    }
    const auto found = std::ranges::find(session.seats(), seat);
    if (found == session.seats().end()) {
        return std::nullopt;
    }
    return m_local[static_cast<usize>(found - session.seats().begin())].player;
}
bool OnlineParty::sameCharacter(const CharacterProfile& profile, const CharacterSave& save) {
    return profile.valid() && profile.name == save.name && profile.character == save.character &&
           profile.color == save.color;
}
void OnlineParty::keep(PartyMember& member, const CharacterProfile& profile) {
    member.save.progress() = profile.progress;
    member.save.gold = profile.gold;
    member.save.levelTotal = profile.levelTotal;
    member.save.autoAttack = profile.autoAttack;
    member.save.helpSeen = profile.helpSeen;
    member.fallen = false;
    member.resultsCheckpoint.reset();
}
bool OnlineParty::checkpoint(const OnlineSession& session, const MatchParty& profiles) {
    if (!admitted(session)) {
        return false;
    }
    for (usize local = 0; local < m_local.size(); ++local) {
        const auto& profile = profiles[session.seats()[local]];
        if (!profile || !sameCharacter(*profile, m_local[local].save)) {
            return false;
        }
    }
    for (usize local = 0; local < m_local.size(); ++local) {
        // the preceding loop validates all local entries of const profiles.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        keep(m_local[local], *profiles[session.seats()[local]]);
    }
    return true;
}
bool OnlineParty::checkpointSeat(const OnlineSession& session, u8 seat,
                                 const CharacterProfile& profile) {
    if (!admitted(session)) {
        return false;
    }
    const auto found = std::ranges::find(session.seats(), seat);
    if (found == session.seats().end()) {
        return false;
    }
    auto& member = m_local[static_cast<usize>(found - session.seats().begin())];
    if (!sameCharacter(profile, member.save)) {
        return false;
    }
    keep(member, profile);
    return true;
}
} // namespace gdl::game
