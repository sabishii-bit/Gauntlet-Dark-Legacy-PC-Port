#include "game/netplay/HostedRoom.h"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

namespace gdl::game {
namespace {
// Match checkpoint capabilities at admission, including development builds that
// share a semver but cannot safely consume one another's replay envelopes.
constexpr u8 kProtocol = 41;
constexpr usize kPending = 16;
constexpr usize kCardLimit = 1024;
constexpr std::chrono::seconds kUnidentifiedLinkLife{5};
enum class Kind : u8 { Game, Join, Roster, Ready, Reject, Card, Hello };
std::vector<u8> packet(Kind kind) {
    return {static_cast<u8>(kind), kProtocol};
}
/** A room string: its length as a u8, then its characters. */
void string(ByteWriter& out, std::string_view value) {
    out.writeU8(static_cast<u8>(value.size()));
    out.writeString(value);
}
std::string string(ByteReader& in) {
    return in.readString(in.readU8());
}
/** A card, up to kCardLimit bytes; longer ones travel as empty (no direct link). */
void card(ByteWriter& out, std::string_view value) {
    const auto size = value.size() <= kCardLimit ? value.size() : 0;
    out.writeU16(static_cast<u16>(size));
    out.writeString(value.substr(0, size));
}
std::string card(ByteReader& in) {
    return in.readString(in.readU16());
}
std::string peerId(u64 id) {
    return std::format("{:032x}", id);
}
bool contentHash(const std::string& text) {
    return text.size() == 64 && std::ranges::all_of(text, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
} // namespace

HostedRoom::HostedRoom(PacketTransport& wire, bool host, u8 players, std::string build,
                       std::string content, bool admitsStarted, u8 expansions)
    : m_wire(wire), m_host(host), m_admitsStarted(host && admitsStarted), m_players(players),
      m_build(std::move(build)), m_content(std::move(content)), m_expansions(expansions),
      m_transport(*this) {
    if (players == 0 || players > 4 || m_build.empty() || m_build.size() > 128 ||
        !contentHash(m_content)) {
        fail(Failure::Protocol);
        return;
    }
    if (host) {
        m_endpointId = peerId(1);
        RoomMember member{m_endpointId, {}, false};
        for (u8 seat = 0; seat < players; ++seat) {
            member.seats.push_back(seat);
        }
        m_room = {"HOSTROOM", m_endpointId, 1, false, {std::move(member)}};
        m_room.settings.expansions = m_expansions;
        m_dirty = true;
    }
}
HostedRoom::~HostedRoom() {
    leave();
}
void HostedRoom::fail(Failure failure) {
    if (m_failure == Failure::None) {
        m_failure = failure;
    }
}
bool HostedRoom::queue(Connection id, std::vector<u8> bytes) {
    const auto found = m_links.find(id);
    if (found == m_links.end() || found->second.pending.size() >= kPending ||
        bytes.size() > PacketTransport::kMaxPacketBytes) {
        return false;
    }
    found->second.pending.push_back(std::move(bytes));
    return true;
}
void HostedRoom::refuse(Connection id, std::vector<u8> bytes) {
    queue(id, std::move(bytes));
    auto& link = m_links.at(id);
    link.rejected = true;
    link.arrived = m_polledAt;
}
std::vector<u8> HostedRoom::joinRequest(std::string_view where) const {
    auto bytes = packet(Kind::Join);
    ByteWriter out(bytes);
    out.writeU8(m_players);
    string(out, m_build);
    string(out, m_content);
    out.writeU8(m_expansions);
    card(out, where);
    return bytes;
}
void HostedRoom::changed(bool membership) {
    if (membership) {
        ++m_room.revision;
        if (!m_room.started) {
            for (auto& member : m_room.members) {
                member.ready = false;
            }
        }
    }
    m_dirty = true;
    for (auto& [id, link] : m_links) {
        if (link.endpointId.empty() || link.rejected) {
            continue;
        }
        if (m_room.started) {
            std::erase_if(link.pending, [](const auto& pending) {
                return !pending.empty() && (pending.front() == static_cast<u8>(Kind::Roster) ||
                                            pending.front() == static_cast<u8>(Kind::Card));
            });
        }
        auto bytes = packet(Kind::Roster);
        ByteWriter out(bytes);
        string(out, link.endpointId);
        out.writeU64(m_room.revision);
        out.writeU8(m_room.started ? 1 : 0);
        out.writeU8(m_room.settings.maxPlayers);
        out.writeU8(m_room.settings.difficulty);
        out.writeU8(m_room.settings.friendlyFire);
        out.writeU8(m_room.settings.camera);
        out.writeU8(m_room.settings.mechanics);
        out.writeU8(m_room.settings.expansions);
        out.writeU8(static_cast<u8>(m_room.members.size()));
        for (const auto& member : m_room.members) {
            string(out, member.endpointId);
            out.writeU8(member.ready ? 1 : 0);
            out.writeU8(static_cast<u8>(member.state));
            out.writeU8(static_cast<u8>(member.seats.size()));
            out.writeBytes(member.seats);
        }
        if (!queue(id, std::move(bytes))) {
            fail(Failure::Connection);
        }
        // Every other member's card follows, so guests can dial each other directly.
        for (const auto& member : m_room.members) {
            const auto where =
                member.endpointId == m_endpointId ? m_wire.address() : m_cards[member.endpointId];
            if (member.endpointId == link.endpointId || where.empty()) {
                continue;
            }
            auto cardBytes = packet(Kind::Card);
            ByteWriter cardOut(cardBytes);
            string(cardOut, member.endpointId);
            card(cardOut, where);
            if (!queue(id, std::move(cardBytes))) {
                fail(Failure::Connection);
            }
        }
    }
}
void HostedRoom::announce(Connection id) {
    const auto found = m_links.find(id);
    if (found == m_links.end()) {
        return;
    }
    auto& link = found->second;
    if (link.announced || link.rejected || link.endpointId.empty() ||
        !m_transport.allowed(link.endpointId) || (link.direct && !link.hello)) {
        return;
    }
    link.announced = true;
    m_events.push_back({PacketTransport::EventType::Connected, id, {}, {}});
}
void HostedRoom::disconnect(Connection id) {
    const auto found = m_links.find(id);
    if (found == m_links.end()) {
        return;
    }
    const auto peer = found->second.endpointId;
    // A direct link reports its end even before it was announced: the dial failed.
    if (found->second.announced || found->second.direct) {
        m_events.push_back({PacketTransport::EventType::Disconnected, id, {}, {}});
    }
    m_wire.close(id);
    m_links.erase(found);
    if (!m_host) {
        if (id == m_hostLink) {
            fail(Failure::Connection);
        }
    } else if (!peer.empty()) {
        const auto member = std::ranges::find(m_room.members, peer, &RoomMember::endpointId);
        if (member != m_room.members.end() &&
            (!m_room.started || member->state == RoomRosterState::Joining)) {
            m_cards.erase(peer);
            std::erase_if(m_room.members, [&](const auto& row) { return row.endpointId == peer; });
            changed(true);
        }
    }
}
void HostedRoom::message(Connection id, std::span<const u8> bytes) {
    auto& link = m_links.at(id);
    if (link.rejected || bytes.empty()) {
        return;
    }
    if (bytes[0] == static_cast<u8>(Kind::Game)) {
        const bool early = !m_host && id == m_hostLink && !link.endpointId.empty() &&
                           m_room.started && m_events.size() < 2;
        if ((!link.announced && !early) || bytes.size() <= 1 ||
            bytes.size() > PacketTransport::kMaxPacketBytes + 1) {
            disconnect(id);
            return;
        }
        m_events.push_back(
            {PacketTransport::EventType::Message, id, {bytes.begin() + 1, bytes.end()}, {}});
        return;
    }
    try {
        ByteReader reader(bytes);
        const auto kind = static_cast<Kind>(reader.readU8());
        const auto version = reader.readU8();
        if (version != kProtocol) {
            if (kind == Kind::Join && m_host && link.endpointId.empty()) {
                refuse(id, {static_cast<u8>(Kind::Reject), version,
                            static_cast<u8>(Failure::Protocol)});
            } else if (!m_host && id == m_hostLink) {
                fail(Failure::Protocol);
            } else {
                disconnect(id);
            }
            return;
        }
        if (kind == Kind::Join && m_host && link.endpointId.empty()) {
            const auto players = reader.readU8();
            const auto build = string(reader);
            const auto content = string(reader);
            const auto expansions = reader.readU8();
            const auto where = card(reader);
            if (!reader.atEnd() || players == 0 || players > 4) {
                disconnect(id);
                return;
            }
            std::array<bool, 4> occupied{};
            for (const auto& member : m_room.members) {
                for (const auto seat : member.seats) {
                    occupied[seat] = true;
                }
            }
            const auto free = m_room.settings.maxPlayers - std::ranges::count(occupied, true);
            Failure failure = Failure::None;
            if (m_room.started && !m_admitsStarted) {
                failure = Failure::Started;
            } else if (build != m_build) {
                failure = Failure::Version;
            } else if (content != m_content) {
                failure = Failure::Assets;
                ++m_assetRefusals;
            } else if ((expansions & m_expansions) != m_expansions) {
                failure = Failure::Expansions;
            } else if (players > free) {
                failure = Failure::Full;
            }
            if (failure != Failure::None) {
                auto rejection = packet(Kind::Reject);
                ByteWriter out(rejection);
                out.writeU8(static_cast<u8>(failure));
                if (failure == Failure::Expansions) {
                    out.writeU8(static_cast<u8>(m_expansions & ~expansions));
                }
                refuse(id, std::move(rejection));
                return;
            }
            link.endpointId = peerId(id + 1);
            if (!where.empty()) {
                m_cards[link.endpointId] = where;
            }
            RoomMember member{link.endpointId, {}, false};
            if (m_room.started || m_hostAlone) {
                member.state = RoomRosterState::Joining;
            }
            for (u8 seat = 0; seat < 4 && member.seats.size() < players; ++seat) {
                if (!occupied[seat]) {
                    member.seats.push_back(seat);
                }
            }
            m_room.members.push_back(std::move(member));
            changed(true);
        } else if (kind == Kind::Roster && !m_host && id == m_hostLink) {
            const auto peer = string(reader);
            RoomSnapshot room{"HOSTROOM", peerId(1), reader.readU64(), false, {}};
            const auto started = reader.readU8();
            room.settings = {reader.readU8(), reader.readU8(), reader.readU8(),
                             reader.readU8(), reader.readU8(), reader.readU8()};
            const auto count = reader.readU8();
            if (started > 1 || count == 0 || count > 4 || !room.settings.valid()) {
                disconnect(id);
                return;
            }
            room.started = started != 0;
            for (u8 i = 0; i < count; ++i) {
                RoomMember member;
                member.endpointId = string(reader);
                const auto ready = reader.readU8();
                const auto state = reader.readU8();
                const auto seats = reader.readU8();
                if (ready > 1 || seats == 0 || seats > 4 ||
                    state > static_cast<u8>(RoomRosterState::Joining) ||
                    (state != 0 && (i == 0 || ready != 0))) {
                    disconnect(id);
                    return;
                }
                member.ready = ready != 0;
                member.state = static_cast<RoomRosterState>(state);
                const auto values = reader.readBytes(seats);
                member.seats.assign(values.begin(), values.end());
                room.members.push_back(std::move(member));
            }
            if (!reader.atEnd() || (!m_endpointId.empty() &&
                                    (peer != m_endpointId ||
                                     room.settings.expansions != m_room.settings.expansions))) {
                disconnect(id);
                return;
            }
            if ((room.settings.expansions & m_expansions) != room.settings.expansions) {
                m_missingExpansions = static_cast<u8>(room.settings.expansions & ~m_expansions);
                fail(Failure::Expansions);
                return;
            }
            m_endpointId = peer;
            link.endpointId = room.hostEndpointId;
            std::erase_if(m_cards, [&](const auto& row) {
                return std::ranges::find(room.members, row.first, &RoomMember::endpointId) ==
                       room.members.end();
            });
            m_room = std::move(room); // OnlineSession validates identities, seats and revision.
            m_dirty = true;
        } else if (kind == Kind::Card && !m_host && id == m_hostLink) {
            const auto peer = string(reader);
            const auto where = card(reader);
            if (!reader.atEnd()) {
                disconnect(id);
                return;
            }
            if (!where.empty()) {
                m_cards[peer] = where;
            }
        } else if (kind == Kind::Hello && !m_host && link.direct && link.endpointId.empty()) {
            // The guest that dialled names itself; it must be a member we are not linked to.
            const auto peer = string(reader);
            const bool member = std::ranges::find(m_room.members, peer, &RoomMember::endpointId) !=
                                m_room.members.end();
            const bool linked = std::ranges::any_of(
                m_links, [&](const auto& row) { return row.second.endpointId == peer; });
            if (!reader.atEnd() || !member || linked || peer == m_endpointId ||
                peer == m_room.hostEndpointId) {
                disconnect(id);
                return;
            }
            link.endpointId = peer;
            link.hello = true;
            announce(id);
        } else if (kind == Kind::Ready && m_host && !link.endpointId.empty()) {
            const auto revision = reader.readU64();
            const auto value = reader.readU8();
            if (!reader.atEnd() || value > 1) {
                disconnect(id);
                return;
            }
            if (revision == m_room.revision && !m_room.started) {
                const auto member =
                    std::ranges::find(m_room.members, link.endpointId, &RoomMember::endpointId);
                if (member == m_room.members.end() || member->state == RoomRosterState::Joining) {
                    return;
                }
                member->ready = value != 0;
                changed(false);
            }
        } else if (kind == Kind::Reject && !m_host && id == m_hostLink && m_endpointId.empty()) {
            const auto reason = reader.readU8();
            if (reason == static_cast<u8>(Failure::Expansions)) {
                const auto missing = reader.readU8();
                if (!reader.atEnd() || missing == 0 || (missing & m_expansions) != 0) {
                    fail(Failure::Protocol);
                } else {
                    m_missingExpansions = missing;
                    fail(Failure::Expansions);
                }
                return;
            }
            if (!reader.atEnd() || reason < static_cast<u8>(Failure::Version) ||
                reason > static_cast<u8>(Failure::Protocol)) {
                fail(Failure::Protocol);
            } else {
                fail(static_cast<Failure>(reason));
            }
        } else {
            disconnect(id);
        }
    } catch (const FormatError&) {
        disconnect(id);
    }
}
RoomService::Update HostedRoom::poll() {
    return poll(std::chrono::steady_clock::now());
}
RoomService::Update HostedRoom::poll(std::chrono::steady_clock::time_point now) {
    m_polledAt = now;
    if (!m_closed && m_failure == Failure::None) {
        for (const auto& event : m_wire.poll()) {
            if (event.type == PacketTransport::EventType::Connected) {
                if (const auto dialled = m_links.find(event.connection); dialled != m_links.end()) {
                    auto& link = dialled->second;
                    if (!link.direct || link.hello) {
                        continue;
                    }
                    auto bytes = packet(Kind::Hello);
                    ByteWriter out(bytes);
                    string(out, m_endpointId);
                    queue(event.connection, std::move(bytes));
                    link.hello = true;
                    announce(event.connection);
                    continue;
                }
                if (m_links.size() >= 4) {
                    m_wire.close(event.connection);
                    continue;
                }
                auto& link = m_links[event.connection];
                link.arrived = now;
                if (!m_host && m_hostLink == 0) {
                    m_hostLink = event.connection;
                    auto bytes = joinRequest(m_wire.address());
                    if (bytes.size() > PacketTransport::kMaxPacketBytes) {
                        bytes = joinRequest({});
                    }
                    queue(event.connection, std::move(bytes));
                } else if (!m_host) {
                    link.direct = true;
                }
            } else if (event.type == PacketTransport::EventType::Disconnected) {
                if (!m_host && event.connection == m_hostLink) {
                    fail(Failure::Connection);
                }
                disconnect(event.connection);
            } else if (m_links.contains(event.connection)) {
                message(event.connection, event.bytes);
            }
        }
        std::vector<Connection> closed;
        for (auto& [id, link] : m_links) {
            if ((link.endpointId.empty() || link.rejected || (link.direct && !link.hello)) &&
                now - link.arrived > kUnidentifiedLinkLife) {
                closed.push_back(id);
                continue;
            }
            while (!link.pending.empty()) {
                const auto sent = m_wire.send(id, link.pending.front(), Delivery::Reliable);
                if (sent == SendResult::Congested) {
                    break;
                }
                if (sent != SendResult::Sent) {
                    closed.push_back(id);
                    break;
                }
                link.pending.pop_front();
            }
        }
        for (const auto id : closed) {
            disconnect(id);
        }
    }
    Update update;
    update.closed = m_closed;
    if (m_failure != Failure::None) {
        switch (m_failure) {
        case Failure::Connection: update.error = "Connection to the room was lost"; break;
        case Failure::Version: update.error = "Game versions do not match"; break;
        case Failure::Assets:
        case Failure::Expansions: update.error = "Game assets do not match"; break;
        case Failure::Full: update.error = "Room has no free player slots"; break;
        case Failure::Started: update.error = "Game has already started"; break;
        case Failure::Protocol: update.error = "Room protocol does not match"; break;
        case Failure::None: break;
        }
    } else if (std::exchange(m_dirty, false)) {
        update.room = m_room;
        update.endpointId = m_endpointId;
    }
    return update;
}
bool HostedRoom::ready(u64 revision, bool value) {
    if (m_closed || m_failure != Failure::None || revision != m_room.revision || m_room.started) {
        return false;
    }
    if (m_host) {
        m_room.members.front().ready = value;
        changed(false);
        return true;
    }
    if (m_hostLink == 0 || !m_links.contains(m_hostLink)) {
        return false;
    }
    auto bytes = packet(Kind::Ready);
    ByteWriter out(bytes);
    out.writeU64(revision);
    out.writeU8(value ? 1 : 0);
    return queue(m_hostLink, std::move(bytes));
}
bool HostedRoom::start(u64 revision) {
    if (!m_host || m_closed || m_failure != Failure::None || revision != m_room.revision ||
        m_room.started || !std::ranges::all_of(m_room.members, [](const auto& row) {
            return row.ready || row.state == RoomRosterState::Joining;
        })) {
        return false;
    }
    m_room.started = true;
    changed(false);
    return true;
}
bool HostedRoom::enter(const std::string& endpointId) {
    if (!m_admitsStarted || m_closed || m_failure != Failure::None || !m_room.started) {
        return false;
    }
    const auto member = std::ranges::find(m_room.members, endpointId, &RoomMember::endpointId);
    if (member == m_room.members.end() || member->state != RoomRosterState::Joining) {
        return false;
    }
    member->state = RoomRosterState::Playing;
    changed(true);
    return true;
}
bool HostedRoom::remove(const std::string& endpointId) {
    if (!m_host || m_closed || m_failure != Failure::None || !m_room.started ||
        endpointId == m_endpointId) {
        return false;
    }
    const auto member = std::ranges::find(m_room.members, endpointId, &RoomMember::endpointId);
    if (member == m_room.members.end()) {
        return false;
    }
    const auto link = std::ranges::find_if(
        m_links, [&](const auto& row) { return row.second.endpointId == endpointId; });
    m_cards.erase(endpointId);
    m_room.members.erase(member);
    if (link != m_links.end()) {
        disconnect(link->first);
    }
    changed(true);
    return true;
}
bool HostedRoom::settings(const RoomSettings& value) {
    if (!m_host || m_closed || m_failure != Failure::None || m_room.started || !value.valid()) {
        return false;
    }
    usize players = 0;
    for (const auto& member : m_room.members) {
        players += member.seats.size();
    }
    if (players > value.maxPlayers) {
        return false;
    }
    auto updated = value;
    updated.expansions = m_expansions;
    if (m_room.settings != updated) {
        m_room.settings = updated;
        changed(true);
    }
    return true;
}
void HostedRoom::leave() {
    if (!std::exchange(m_closed, true)) {
        for (const auto& [id, link] : m_links) {
            m_wire.close(id);
        }
        m_links.clear();
    }
}
bool HostedRoom::Transport::configurePeer(std::string identity, bool host) {
    return identity == m_room.m_endpointId && host == m_room.m_host;
}
bool HostedRoom::Transport::authorizePeers(std::span<const std::string> peers) {
    m_allowed = {peers.begin(), peers.end()};
    // A guest's host link is announced by connectPeer, so the session expects it.
    std::vector<Connection> ids;
    for (const auto& [id, link] : m_room.m_links) {
        if (m_room.m_host || link.direct) {
            ids.push_back(id);
        }
    }
    for (const auto id : ids) {
        m_room.announce(id);
    }
    return true;
}
std::optional<PacketTransport::Connection>
HostedRoom::Transport::connectPeer(const std::string& endpointId) {
    if (m_room.m_host || !m_allowed.contains(endpointId)) {
        return std::nullopt;
    }
    if (endpointId == m_room.m_room.hostEndpointId) {
        for (auto& [id, link] : m_room.m_links) {
            if (link.endpointId == endpointId && !link.announced) {
                link.announced = true;
                m_room.m_events.insert(m_room.m_events.begin(),
                                       Event{EventType::Connected, id, {}, {}});
                return id;
            }
        }
        return std::nullopt;
    }
    if (std::ranges::any_of(m_room.m_links,
                            [&](const auto& row) { return row.second.endpointId == endpointId; })) {
        return std::nullopt;
    }
    const auto where = m_room.m_cards.find(endpointId);
    if (where == m_room.m_cards.end() || where->second.empty()) {
        return std::nullopt;
    }
    const auto id = m_room.m_wire.dial(where->second);
    if (!id || *id == 0 || m_room.m_links.contains(*id)) {
        return std::nullopt;
    }
    auto& link = m_room.m_links[*id];
    link.endpointId = endpointId;
    link.direct = true;
    link.arrived = m_room.m_polledAt;
    return id;
}
std::optional<std::string> HostedRoom::Transport::peer(Connection connection) const {
    const auto found = m_room.m_links.find(connection);
    return found == m_room.m_links.end() ? std::nullopt : std::optional{found->second.endpointId};
}
PacketTransport::SendResult
HostedRoom::Transport::send(Connection connection, std::span<const u8> bytes, Delivery delivery) {
    const auto found = m_room.m_links.find(connection);
    if (found == m_room.m_links.end() || !found->second.announced ||
        !m_allowed.contains(found->second.endpointId)) {
        return SendResult::Disconnected;
    }
    if (bytes.empty() || bytes.size() > kMaxPacketBytes) {
        return SendResult::Invalid;
    }
    if (!found->second.pending.empty()) {
        return SendResult::Congested;
    }
    std::vector<u8> payload{static_cast<u8>(Kind::Game)};
    payload.insert(payload.end(), bytes.begin(), bytes.end());
    return m_room.m_wire.send(connection, payload, delivery);
}
std::vector<PacketTransport::Event> HostedRoom::Transport::poll() {
    return std::exchange(m_room.m_events, {});
}
std::optional<PacketTransport::Statistics>
HostedRoom::Transport::statistics(Connection connection) const {
    return m_room.m_wire.statistics(connection);
}
void HostedRoom::Transport::close(Connection connection) {
    m_room.disconnect(connection);
}
} // namespace gdl::game
