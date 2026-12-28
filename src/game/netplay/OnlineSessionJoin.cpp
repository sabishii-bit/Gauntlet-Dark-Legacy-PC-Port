#include <algorithm>
#include <utility>

#include "engine/io/Sha256.h"

#include "game/characters/CharacterProfile.h"
#include "game/netplay/SessionWire.h"

namespace gdl::game {
namespace {
using namespace session_wire;
constexpr usize kOpeningLimit = 960;
constexpr u8 kVersion = 1;
constexpr u8 kJoinDigestVersion = 1;

std::string hash(const std::vector<u8>& bytes) {
    Sha256 sha;
    sha.update(bytes);
    return sha.hex();
}

std::string joinScope(const RoomSnapshot& room, const std::string& guest, u64 start) {
    std::vector<u8> bytes;
    ByteWriter out(bytes);
    string(out, "gdl-native-join-scope");
    out.writeU8(kVersion);
    string(out, room.hostEndpointId);
    string(out, guest);
    out.writeU64(start);
    return hash(bytes);
}

std::string joinDigest(const RoomSettings& settings,
                       const OnlineSession::NativeContract& contract) {
    std::vector<u8> bytes;
    ByteWriter out(bytes);
    string(out, "gdl-native-join-setup");
    out.writeU8(kJoinDigestVersion);
    out.writeU16(60);
    out.writeU8(settings.maxPlayers);
    out.writeU8(settings.difficulty);
    out.writeU8(settings.friendlyFire);
    out.writeU8(settings.camera);
    out.writeU8(settings.mechanics);
    out.writeU8(settings.expansions);
    out.writeBytes(nativeBytes(NativeKind::Offer, {}, contract));
    return hash(bytes);
}

struct JoinRequestCommand {
    static std::vector<u8> encode(u8 seat, u8 count, const CharacterProfile& profile) {
        std::vector<u8> bytes;
        if (const auto payload = CharacterProfilePacket::encode(profile)) {
            ByteWriter out(bytes);
            out.writeU32(kJoinRequest);
            out.writeU8(kVersion);
            out.writeU8(seat);
            out.writeU8(count);
            out.writeBytes(*payload);
        }
        return bytes;
    }

    static std::optional<CharacterProfile> decode(std::span<const u8> bytes, u8 seat, usize count) {
        if (bytes.size() < 7 || bytes.size() > 7 + CharacterProfilePacket::kMaxBytes ||
            readU32LE(bytes, 0) != kJoinRequest || bytes[4] != kVersion || bytes[5] != seat ||
            bytes[6] != count) {
            return {};
        }
        return CharacterProfilePacket::decode(bytes.subspan(7));
    }
};
}

bool OnlineSession::joiningLink(const std::string& endpoint) const {
    if (!m_room) {
        return false;
    }
    const auto row = std::ranges::find(m_room->members, endpoint, &RoomMember::endpointId);
    if (row == m_room->members.end() || row->state != RoomRosterState::Joining) {
        return false;
    }
    const auto link = m_links.find(endpoint);
    return !m_native || link == m_links.end() || !m_native->admitted.contains(link->second);
}

void OnlineSession::abandonJoin(const std::string& endpoint) {
    const auto link = m_links.find(endpoint);
    if (link == m_links.end()) {
        return;
    }
    const auto connection = link->second;
    if (m_native) {
        m_native->joins.erase(connection);
    }
    m_service.remove(endpoint);
    m_transport.close(connection);
    m_links.erase(link);
}

bool OnlineSession::joiningStage() const {
    return m_joinEpoch != 0 && m_match.context().epoch == m_joinEpoch;
}

std::span<const u8> OnlineSession::joiningOpening() const {
    return joiningStage() && m_native ? std::span<const u8>{m_native->opening}
                                      : std::span<const u8>{};
}

usize OnlineSession::pendingJoins() const {
    if (!m_host || !m_native || !m_room) {
        return 0;
    }
    return static_cast<usize>(std::ranges::count_if(m_room->members, [&](const auto& row) {
        const auto link = m_links.find(row.endpointId);
        if (row.state != RoomRosterState::Joining || link == m_links.end()) {
            return false;
        }
        const auto join = m_native->joins.find(link->second);
        return join != m_native->joins.end() && join->second.profiles == row.seats.size();
    }));
}

bool OnlineSession::joinMessage(Connection connection, const std::string& endpoint,
                                std::span<const u8> bytes) {
    if (!m_native || !m_room) {
        return false;
    }
    if (m_host) {
        const auto found = m_native->joins.find(connection);
        if (found == m_native->joins.end()) {
            return false;
        }
        auto& join = found->second;
        if (!join.committed) {
            const auto message = decodeNative(bytes);
            if (!message || message->kind != NativeKind::Acknowledge ||
                message->scope != join.scope || message->setup != join.digest ||
                !join.outgoing.empty()) {
                return false;
            }
            join.committed = true;
            join.outgoing.push_back(
                nativeBytes(NativeKind::Commit, join.scope, *nativeContract(), join.digest));
            return true;
        }
        const auto row = std::ranges::find(m_room->members, endpoint, &RoomMember::endpointId);
        if (row == m_room->members.end() || join.profiles >= row->seats.size() ||
            !join.outgoing.empty()) {
            return false;
        }
        const auto seat = row->seats[join.profiles];
        auto profile = JoinRequestCommand::decode(bytes, seat, row->seats.size());
        if (!profile || !profile->valid()) {
            return false;
        }
        join.party[seat] = std::move(profile);
        ++join.profiles;
        return true;
    }
    if (endpoint != m_room->hostEndpointId) {
        return false;
    }
    auto& join = m_native->joins[connection];
    if (!join.committed) {
        const auto message = decodeNative(bytes);
        if (!message) {
            return false;
        }
        if (join.scope.empty()) {
            if (message->kind != NativeKind::JoinOffer || !message->contract ||
                message->revision > m_room->revision ||
                message->contract->identity != m_native->local) {
                m_failureDetail =
                    "Native simulation executable, runtime, content or language differs";
                return false;
            }
            join.scope = joinScope(*m_room, m_endpointId, message->revision);
            if (message->scope != join.scope) {
                return false;
            }
            m_native->contract = message->contract;
            join.digest = joinDigest(m_room->settings, *message->contract);
            return true;
        }
        if (message->scope != join.scope || message->setup != join.digest) {
            return false;
        }
        if (!join.sealed && message->kind == NativeKind::Seal) {
            join.sealed = true;
            join.outgoing.push_back(
                nativeBytes(NativeKind::Acknowledge, join.scope, *nativeContract(), join.digest));
            return true;
        }
        join.committed =
            join.sealed && message->kind == NativeKind::Commit && join.outgoing.empty();
        return join.committed;
    }
    if (!m_native->sentProfiles || !join.outgoing.empty()) {
        return false;
    }
    if (!m_native->gotOpening) {
        if (bytes.size() < 5 || bytes.size() > kOpeningLimit + 5 ||
            readU32LE(bytes, 0) != kJoinOpening || bytes[4] != kVersion) {
            return false;
        }
        m_native->opening.assign(bytes.begin() + 5, bytes.end());
        m_native->gotOpening = true;
        return true;
    }
    const auto packet = MatchControlPacket::decode(bytes);
    if (!packet || packet->kind != MatchControlKind::Prepare ||
        !MatchContext::admitsMembers(packet->context.transition)) {
        return false;
    }
    const auto& next = packet->context;
    const auto peer = next.owners[m_seats.front()];
    for (usize seat = 0; seat < next.owners.size(); ++seat) {
        if ((next.owners[seat] == peer) != (std::ranges::find(m_seats, seat) != m_seats.end())) {
            return false;
        }
    }
    if (!m_match.openJoin(peer, connection, next)) {
        return false;
    }
    m_joinEpoch = next.epoch;
    m_native->contract->rules.scene = next.scene;
    m_native->contract->rules.startupDelay = next.inputLead;
    m_native->joins.clear();
    m_wait = 0;
    return true;
}

bool OnlineSession::advanceJoins(f64 seconds) {
    if (!m_room || !m_native || !m_room->started) {
        return true;
    }
    if (m_phase == Phase::Waiting && !m_earlyParty.empty()) {
        const auto early = std::exchange(m_earlyParty, {});
        for (const auto& event : early) {
            if (!joinMessage(event.connection, m_room->hostEndpointId, event.bytes)) {
                return false;
            }
        }
    }
    const auto& current = m_match.context();
    if (m_partyEpoch != current.epoch && MatchContext::admitsMembers(current.transition)) {
        if (const auto* profiles = m_match.travelParty()) {
            if (joiningStage()) {
                for (usize i = 0; i < m_seats.size(); ++i) {
                    if ((*profiles)[m_seats[i]] != m_selections[i]) {
                        return false;
                    }
                }
                m_phase = Phase::Starting;
                m_wait = 0;
            }
            m_admittedParty = *profiles;
            m_partyEpoch = current.epoch;
        }
    }
    if (!m_host && m_phase == Phase::Active && current.epoch != 0) {
        for (const auto& row : m_room->members) {
            const auto link = m_links.find(row.endpointId);
            if (row.state == RoomRosterState::Playing && row.endpointId != m_room->hostEndpointId &&
                link != m_links.end()) {
                m_match.adoptDirect(current.owners[row.seats.front()], link->second);
            }
        }
    }
    if ((m_host && m_phase != Phase::Active) ||
        (!m_host && (m_phase != Phase::Waiting || m_joinEpoch != 0))) {
        return true;
    }
    for (const auto& row : m_room->members) {
        if (m_host ? !joiningLink(row.endpointId) : row.endpointId != m_room->hostEndpointId) {
            continue;
        }
        const auto link = m_links.find(row.endpointId);
        if (link == m_links.end()) {
            continue;
        }
        const auto connection = link->second;
        auto& join = m_native->joins[connection];
        if (m_host && join.scope.empty()) {
            join.scope = joinScope(*m_room, row.endpointId, m_native->startRevision);
            join.digest = joinDigest(m_room->settings, *nativeContract());
            join.outgoing.push_back(nativeBytes(NativeKind::JoinOffer, join.scope,
                                                *nativeContract(), {}, m_native->startRevision));
            join.outgoing.push_back(
                nativeBytes(NativeKind::Seal, join.scope, *nativeContract(), join.digest));
        }
        if (!m_host && join.committed && !m_native->sentProfiles &&
            m_selections.size() == m_seats.size()) {
            for (usize i = 0; i < m_seats.size(); ++i) {
                auto packet =
                    JoinRequestCommand::encode(m_seats[i], m_localPlayers, m_selections[i]);
                if (packet.empty()) {
                    return false;
                }
                join.outgoing.push_back(std::move(packet));
            }
            m_native->sentProfiles = true;
        }
        join.elapsed += seconds;
        if (m_host && !join.committed && join.elapsed >= kStartTimeout) {
            abandonJoin(row.endpointId);
            continue;
        }
        while (!join.outgoing.empty()) {
            const auto result = m_transport.send(connection, join.outgoing.front(),
                                                 PacketTransport::Delivery::Reliable);
            if (result == PacketTransport::SendResult::Congested) {
                break;
            }
            if (result != PacketTransport::SendResult::Sent) {
                if (!m_host) {
                    return false;
                }
                abandonJoin(row.endpointId);
                break;
            }
            join.outgoing.pop_front();
        }
    }
    return true;
}

bool OnlineSession::prepareTravel(u32 scene, const MatchParty& profiles, bool challengeWon,
                                  std::span<const u8> opening) {
    return !challengeWon && prepareMembers(scene, profiles, opening, MatchTransition::Travel, {});
}

bool OnlineSession::prepareRegroup(u32 scene, const MatchParty& profiles,
                                   std::span<const Connection> verified) {
    return prepareMembers(scene, profiles, {}, MatchTransition::Regroup, verified);
}

bool OnlineSession::prepareMembers(u32 scene, const MatchParty& profiles,
                                   std::span<const u8> opening, MatchTransition transition,
                                   std::span<const Connection> verified) {
    if (!m_host || m_phase != Phase::Active || m_match.phase() != MatchSession::Phase::Running ||
        !m_room || !m_native || opening.size() > kOpeningLimit || scene == 0 || scene > 65535) {
        return false;
    }
    auto owners = m_match.activeOwners();
    auto party = profiles;
    std::vector<MatchLink> links;
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (const auto connection = m_match.directCarrier(peer)) {
            links.push_back({peer, *connection});
        }
    }
    std::vector<std::pair<std::string, Connection>> admitted;
    for (const auto& row : m_room->members) {
        if (!joiningLink(row.endpointId)) {
            continue;
        }
        const auto link = m_links.find(row.endpointId);
        if (link == m_links.end()) {
            continue;
        }
        const auto join = m_native->joins.find(link->second);
        if ((transition == MatchTransition::Regroup &&
             std::ranges::find(verified, link->second) == verified.end()) ||
            join == m_native->joins.end() || join->second.profiles != row.seats.size() ||
            std::ranges::any_of(row.seats, [&](u8 seat) { return owners[seat] != 0; })) {
            continue;
        }
        const auto peer = m_match.nextPeer();
        std::vector<u8> bytes;
        ByteWriter out(bytes);
        out.writeU32(kJoinOpening);
        out.writeU8(kVersion);
        out.writeBytes(opening);
        if (peer == 0 || !m_match.admitPeer(peer, link->second, std::move(bytes))) {
            continue;
        }
        for (const auto seat : row.seats) {
            owners[seat] = peer;
            party[seat] = join->second.party[seat];
        }
        admitted.emplace_back(row.endpointId, link->second);
        links.push_back({peer, link->second});
    }
    const auto lead = LeadChoiceStrategy::choose(owners, links, m_transport);
    if (!m_match.prepare(scene, transition, &party, nullptr, false, owners, lead)) {
        m_match.cancelAdmissions();
        return false;
    }
    for (const auto& [endpoint, connection] : admitted) {
        m_native->joins.erase(connection);
        m_native->admitted.insert(connection);
        if (!m_service.enter(endpoint)) {
            m_match.disconnected(connection);
            continue;
        }
    }
    m_admittedParty = std::move(party);
    m_partyEpoch = m_match.context().epoch;
    return true;
}

std::vector<OnlineSession::Follower> OnlineSession::followers() const {
    std::vector<Follower> result;
    if (!m_room || !m_host || !m_native || m_phase != Phase::Active) {
        return result;
    }
    for (const auto& row : m_room->members) {
        const auto link = m_links.find(row.endpointId);
        if (link == m_links.end() || !joiningLink(row.endpointId)) {
            continue;
        }
        const auto join = m_native->joins.find(link->second);
        if (join != m_native->joins.end() && join->second.committed &&
            join->second.outgoing.empty()) {
            result.push_back({link->second, join->second.profiles == row.seats.size()});
        }
    }
    return result;
}

std::optional<MatchParty> OnlineSession::joiningProfiles(Connection connection) const {
    if (m_native && m_host && m_phase == Phase::Active) {
        const auto join = m_native->joins.find(connection);
        if (join != m_native->joins.end() && join->second.committed) {
            return join->second.party;
        }
    }
    return {};
}

std::vector<PacketTransport::Event> OnlineSession::takeFeed() {
    return std::exchange(m_feed, {});
}

bool OnlineSession::sendFeed(Connection connection, std::span<const u8> payload) {
    if (!m_native || payload.empty() || payload.size() > PacketTransport::kMaxPacketBytes - 4 ||
        !m_native->joins.contains(connection) || !m_native->joins.at(connection).committed) {
        return false;
    }
    std::vector<u8> bytes;
    ByteWriter out(bytes);
    out.writeU32(kFollow);
    out.writeBytes(payload);
    return m_transport.send(connection, bytes, PacketTransport::Delivery::Reliable) ==
           PacketTransport::SendResult::Sent;
}

bool OnlineSession::reportProgress(f32 progress, std::span<const u8> payload) {
    if (m_host || !m_room || m_phase != Phase::Waiting || m_joinEpoch != 0) {
        return false;
    }
    m_joinProgress = std::clamp(progress, 0.f, 1.f);
    const auto link = m_links.find(m_room->hostEndpointId);
    return link != m_links.end() && sendFeed(link->second, payload);
}
}
