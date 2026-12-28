#pragma once

#include <chrono>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "engine/net/PeerTransport.h"

#include "game/netplay/RoomService.h"

namespace gdl::game {
/** Local-host room authority over an already authenticated packet adapter.
 * Implements the same admission/roster boundaries as a managed room service.
 * No HTTP server, public directory, gameplay rules or vendor API lives here. */
class HostedRoom final : public RoomService {
public:
    enum class Failure : u8 {
        None,
        Connection,
        Version,
        Assets,
        Full,
        Started,
        Protocol,
        Expansions
    };
    HostedRoom(PacketTransport& wire, bool host, u8 players, std::string build, std::string content,
               bool admitsStarted = false, u8 expansions = 0);
    ~HostedRoom() override;
    HostedRoom(const HostedRoom&) = delete;
    HostedRoom& operator=(const HostedRoom&) = delete;
    HostedRoom(HostedRoom&&) = delete;
    HostedRoom& operator=(HostedRoom&&) = delete;
    PeerTransport& transport() { return m_transport; }
    void hostAlone() {
        if (m_host && !m_room.started) {
            m_admitsStarted = true;
            m_hostAlone = true;
        }
    }
    Failure failure() const { return m_failure; }
    u8 missingExpansions() const { return m_missingExpansions; }
    /** The host's: how many joins it refused for different game assets. */
    u32 assetRefusals() const { return m_assetRefusals; }
    Update poll() override;
    Update poll(std::chrono::steady_clock::time_point now);
    bool ready(u64 revision, bool value = true) override;
    bool start(u64 revision) override;
    bool remove(const std::string& endpointId) override;
    bool enter(const std::string& endpointId) override;
    bool settings(const RoomSettings& value);
    void leave() override;

private:
    using Connection = PacketTransport::Connection;
    using Event = PacketTransport::Event;
    using SendResult = PacketTransport::SendResult;
    using Delivery = PacketTransport::Delivery;
    class Transport final : public PeerTransport {
    public:
        explicit Transport(HostedRoom& room) : m_room(room) {}
        bool configurePeer(std::string identity, bool host) override;
        bool authorizePeers(std::span<const std::string> peers) override;
        std::optional<Connection> connectPeer(const std::string& endpointId) override;
        std::optional<std::string> peer(Connection connection) const override;
        SendResult send(Connection connection, std::span<const u8> bytes,
                        Delivery delivery) override;
        std::vector<Event> poll() override;
        std::optional<Statistics> statistics(Connection connection) const override;
        void close(Connection connection) override;
        bool allowed(const std::string& endpointId) const { return m_allowed.contains(endpointId); }

    private:
        HostedRoom& m_room;
        std::set<std::string> m_allowed;
    };
    struct Link {
        std::string endpointId;
        std::deque<std::vector<u8>> pending;
        bool announced = false;
        bool rejected = false;
        bool direct = false;
        bool hello = false;
        std::chrono::steady_clock::time_point arrived;
    };
    void message(Connection id, std::span<const u8> bytes);
    void disconnect(Connection id);
    void changed(bool membership);
    void announce(Connection id);
    bool queue(Connection id, std::vector<u8> bytes);
    void refuse(Connection id, std::vector<u8> bytes);
    std::vector<u8> joinRequest(std::string_view where) const;
    void fail(Failure failure);
    PacketTransport& m_wire;
    bool m_host;
    bool m_admitsStarted;
    bool m_hostAlone = false;
    u8 m_players;
    std::string m_build;
    std::string m_content;
    u8 m_expansions;
    u8 m_missingExpansions = 0;
    std::string m_endpointId;
    RoomSnapshot m_room;
    std::map<Connection, Link> m_links;
    std::map<std::string, std::string> m_cards; ///< where each member can be dialled
    Connection m_hostLink = 0;                  ///< a guest's link to the host
    std::vector<Event> m_events;
    std::chrono::steady_clock::time_point m_polledAt;
    bool m_dirty = false;
    bool m_closed = false;
    Failure m_failure = Failure::None;
    u32 m_assetRefusals = 0;
    Transport m_transport;
};
} // namespace gdl::game
