#pragma once

#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "engine/core/Types.h"
#include "engine/net/PeerTransport.h"

#include "game/netplay/RoomService.h"

namespace gdl::test {
class MeshTransport final : public PeerTransport {
public:
    struct Link {
        MeshTransport* remote = nullptr;
        Connection theirs = 0;
    };
    struct Delayed {
        u64 due = 0;
        Event event;
    };

    explicit MeshTransport(std::vector<MeshTransport*>& mesh) : m_mesh(mesh) {}

    bool configurePeer(std::string peer, bool isHost) override {
        identity = std::move(peer);
        host = isHost;
        return true;
    }
    bool authorizePeers(std::span<const std::string> peers) override {
        authorized.assign(peers.begin(), peers.end());
        return true;
    }
    std::optional<Connection> connectPeer(const std::string& peer) override {
        for (const auto& [mine, link] : links) {
            if (link.remote->identity == peer) {
                return mine;
            }
        }
        const auto remote = std::ranges::find(m_mesh, peer, &MeshTransport::identity);
        if (remote == m_mesh.end() || *remote == this) {
            return std::nullopt;
        }
        const Connection mine = next++;
        const Connection theirs = (*remote)->next++;
        links[mine] = {*remote, theirs};
        (*remote)->links[theirs] = {this, mine};
        events.push_back({EventType::Connected, mine, {}, {}});
        (*remote)->events.push_back({EventType::Connected, theirs, {}, {}});
        return mine;
    }
    std::optional<std::string> peer(Connection connection) const override {
        const auto found = links.find(connection);
        return found == links.end() ? std::nullopt : std::optional{found->second.remote->identity};
    }
    SendResult send(Connection connection, std::span<const u8> bytes,
                    [[maybe_unused]] Delivery delivery) override {
        const auto found = links.find(connection);
        if (found == links.end()) {
            return SendResult::Disconnected;
        }
        auto& remote = *found->second.remote;
        Event event{EventType::Message, found->second.theirs, {bytes.begin(), bytes.end()}, {}};
        if (latency == 0) {
            remote.events.push_back(std::move(event));
        } else {
            remote.delayed.push_back({remote.polls + latency, std::move(event)});
        }
        return SendResult::Sent;
    }
    std::vector<Event> poll() override {
        ++polls;
        for (auto& delivery : delayed) {
            if (delivery.due <= polls) {
                events.push_back(std::move(delivery.event));
            }
        }
        std::erase_if(delayed, [this](const Delayed& delivery) { return delivery.due <= polls; });
        return std::exchange(events, {});
    }
    std::optional<Statistics> statistics([[maybe_unused]] Connection connection) const override {
        return std::nullopt;
    }
    void close(Connection connection) override {
        const auto found = links.find(connection);
        if (found == links.end()) {
            return;
        }
        const auto link = found->second;
        links.erase(found);
        events.push_back({EventType::Disconnected, connection, {}, {}});
        if (link.remote->links.erase(link.theirs) != 0) {
            link.remote->events.push_back({EventType::Disconnected, link.theirs, {}, {}});
        }
    }
    void detach() {
        links.clear();
        events.clear();
        delayed.clear();
    }

    std::string identity;
    bool host = false;
    u64 latency = 0;
    u64 polls = 0;
    std::vector<std::string> authorized;
    std::map<Connection, Link> links;
    std::vector<Event> events;
    std::vector<Delayed> delayed;
    Connection next = 1;

private:
    std::vector<MeshTransport*>& m_mesh;
};

class SharedRoomService final : public game::RoomService {
public:
    SharedRoomService(game::RoomSnapshot& room, std::string peer)
        : m_room(room), m_peer(std::move(peer)) {}

    Update poll() override { return {m_room, m_peer, {}, closed}; }
    bool ready(u64 revision, bool value) override {
        if (revision != m_room.revision || m_room.started) {
            return false;
        }
        for (auto& member : m_room.members) {
            if (member.endpointId == m_peer) {
                member.ready = value;
            }
        }
        return true;
    }
    bool start(u64 revision) override {
        if (m_peer != m_room.hostEndpointId || revision != m_room.revision || m_room.started ||
            !std::ranges::all_of(m_room.members, &game::RoomMember::ready)) {
            return false;
        }
        m_room.started = true;
        return true;
    }
    void leave() override { closed = true; }

    bool closed = false;

private:
    game::RoomSnapshot& m_room;
    std::string m_peer;
};

}
