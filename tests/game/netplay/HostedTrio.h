#pragma once

#include <array>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/net/PacketTransport.h"

#include "FakeMechanic.h"
#include "game/characters/CharacterProfile.h"
#include "game/config/GameConfig.h"
#include "game/mechanics/MechanicCatalog.h"
#include "game/netplay/HostedRoom.h"
#include "game/netplay/MatchSession.h"
#include "game/netplay/OnlineSession.h"
#include "game/online/AgreedSetup.h"
#include "game/rollback/InputCommand.h"
#include "game/rollback/RollbackSessionHarness.h"

namespace gdl::test::hosted {
inline const game::MechanicCatalog& offered() {
    static const game::MechanicCatalog kCatalog = [] {
        game::MechanicCatalog mechanics;
        for (const std::string_view id : {"alpha", "beta", "gamma"}) {
            REQUIRE(mechanics.add(FakeMechanic::descriptor(id)));
        }
        return mechanics;
    }();
    return kCatalog;
}

struct MeshWire final : PacketTransport {
    struct Peer {
        MeshWire* wire;
        Connection id;
    };
    std::string name;
    std::vector<MeshWire*>* mesh = nullptr;
    std::vector<Event> incoming;
    std::map<Connection, Peer> links;
    std::map<Connection, usize> sentOn;
    std::optional<std::vector<Event>> recorded;
    Connection next = 1;

    std::map<std::string, s32> pings;

    bool holdDials = false;
    std::vector<std::pair<MeshWire*, Event>> held;
    std::string address() const override { return "card:" + name; }
    std::optional<Connection> dial(const std::string& card) override {
        for (auto* wire : *mesh) {
            if (wire != this && wire->address() == card) {
                return connect(*wire, holdDials);
            }
        }
        return std::nullopt;
    }
    Connection connect(MeshWire& other, bool hold = false) {
        const auto mine = next++;
        const auto theirs = other.next++;
        links[mine] = {&other, theirs};
        other.links[theirs] = {this, mine};
        Event here{EventType::Connected, mine, {}, {}};
        Event there{EventType::Connected, theirs, {}, {}};
        if (hold) {
            held.emplace_back(this, std::move(here));
            held.emplace_back(&other, std::move(there));
        } else {
            incoming.push_back(std::move(here));
            other.incoming.push_back(std::move(there));
        }
        return mine;
    }

    void release() {
        for (auto& [wire, event] : std::exchange(held, {})) {
            wire->incoming.push_back(std::move(event));
        }
    }
    SendResult send(Connection id, std::span<const u8> bytes, Delivery /*delivery*/) override {
        const auto found = links.find(id);
        if (found == links.end()) {
            return SendResult::Disconnected;
        }
        ++sentOn[id];
        if (recorded) {
            recorded->push_back({EventType::Message, id, {bytes.begin(), bytes.end()}, {}});
        }
        found->second.wire->incoming.push_back(
            {EventType::Message, found->second.id, {bytes.begin(), bytes.end()}, {}});
        return SendResult::Sent;
    }
    std::vector<Event> poll() override { return std::exchange(incoming, {}); }
    std::optional<Statistics> statistics(Connection connection) const override {
        const auto link = links.find(connection);
        if (link == links.end()) {
            return std::nullopt;
        }
        const auto ping = pings.find(link->second.wire->name);
        if (ping == pings.end()) {
            return std::nullopt;
        }
        Statistics figures;
        figures.pingMs = ping->second;
        return figures;
    }
    void close(Connection id) override {
        const auto found = links.find(id);
        if (found == links.end()) {
            return;
        }
        const auto peer = found->second;
        links.erase(found);

        incoming.push_back({EventType::Disconnected, id, {}, {}});
        if (peer.wire->links.erase(peer.id) != 0) {
            peer.wire->incoming.push_back({EventType::Disconnected, peer.id, {}, {}});
        }
    }
    std::optional<Connection> linkTo(const MeshWire& other) const {
        for (const auto& [id, peer] : links) {
            if (peer.wire == &other) {
                return id;
            }
        }
        return std::nullopt;
    }
};
struct Trio {
    std::vector<MeshWire*> mesh;
    MeshWire a, b, c;
    game::HostedRoom hostRoom, firstRoom, secondRoom;
    game::OnlineSession host, first, second;
    RollbackSessionHarness hostInputs, firstInputs, secondInputs;
    enum class SecondGuest { AtStart, Later, HostAlone };
    explicit Trio(SecondGuest when = SecondGuest::AtStart, bool admitsStarted = false,
                  u8 secondPlayers = 1, const std::string& secondBuild = "test",
                  const std::string& secondRuntime = "test-runtime", u32 startupScene = 1,
                  std::array<u8, 3> expansions = {},
                  const std::string& secondData = std::string(64, 'b'),
                  const std::string& secondLanguage = "en")
        : hostRoom(a, true, 1, "test", std::string(64, 'a'), admitsStarted, expansions[0]),
          firstRoom(b, false, 1, "test", std::string(64, 'a'), false, expansions[1]),
          secondRoom(c, false, secondPlayers, secondBuild, std::string(64, 'a'), false,
                     expansions[2]),
          host(hostRoom, hostRoom.transport(), true, 1),
          first(firstRoom, firstRoom.transport(), false, 1),
          second(secondRoom, secondRoom.transport(), false, secondPlayers) {
        a.name = "host";
        b.name = "first";
        c.name = "second";
        mesh = {&a, &b, &c};
        for (auto* wire : mesh) {
            wire->mesh = &mesh;
        }

        if (when != SecondGuest::HostAlone) {
            REQUIRE(b.dial(a.address()));
        }
        if (when == SecondGuest::AtStart) {
            dialSecond();
        }
        const game::OnlineSession::NativeIdentity identity{
            "test", "test-runtime", std::string(64, 'a'), std::string(64, 'b'), "en"};
        game::OnlineSession::NativeRules rules;
        rules.scene = startupScene;
        REQUIRE(host.configureNative(identity, rules));
        REQUIRE(first.configureNative(identity));
        REQUIRE(second.configureNative(
            {secondBuild, secondRuntime, identity.content, secondData, secondLanguage}));
        game::CharacterProfile profile;
        profile.name = "TEST";
        for (auto* session : {&host, &first}) {
            REQUIRE(session->select(std::vector<game::CharacterProfile>(1, profile)));
        }
        REQUIRE(second.select(std::vector<game::CharacterProfile>(secondPlayers, profile)));
    }
    void dialSecond() { REQUIRE(c.dial(a.address())); }
    ~Trio() {
        hostInputs.clear();
        firstInputs.clear();
        secondInputs.clear();
        for (auto* session : {&host, &first, &second}) {
            session->leave();
        }
        for (auto* room : {&hostRoom, &firstRoom, &secondRoom}) {
            room->leave();
        }
    }
    Trio(const Trio&) = delete;
    Trio& operator=(const Trio&) = delete;
    Trio(Trio&&) = delete;
    Trio& operator=(Trio&&) = delete;
    static std::vector<game::InputCommand> localCommands(game::OnlineSession& session,
                                                         const RollbackSessionHarness& timeline) {
        std::vector<game::InputCommand> result;
        const auto& context = session.match().context();
        for (usize seat = 0; seat < context.owners.size(); ++seat) {
            if (context.owners[seat] != session.match().localPeer()) {
                continue;
            }
            game::InputCommand command;
            command.epoch = context.epoch;
            command.tick = timeline.sampleTick();
            command.grant = context.grants[seat];
            command.seat = static_cast<u8>(seat);
            result.push_back(command);
        }
        return result;
    }

    void startStage() {
        const std::array peers{&host, &first, &second};
        const auto present = std::span{peers}.first(second.connected() ? 3 : 2);
        for (auto* session : present) {
            REQUIRE(session->ready());
        }
        pump();
        REQUIRE(host.start());
        pump();
        REQUIRE(host.match().prepare(1));
        pump();
        REQUIRE(hostInputs.bind(host.match()));
        REQUIRE(firstInputs.bind(first.match()));
        if (second.connected()) {
            REQUIRE(secondInputs.bind(second.match()));
        }
        for (auto* session : present) {
            REQUIRE(session->match().loaded());
        }
        pump();
        for (auto* session : present) {
            REQUIRE(session->match().phase() == game::MatchSession::Phase::Running);
        }
    }

    void measure() {
        a.pings = {{"first", 30}, {"second", 50}};
        b.pings = {{"host", 30}, {"second", 10}};
        c.pings = {{"host", 50}, {"first", 10}};
    }

    static std::map<u8, std::optional<s32>> figures(const game::OnlineSession& session) {
        std::map<u8, std::optional<s32>> result;
        for (const auto& member : session.memberLinks()) {
            result[member.peer] =
                member.link ? std::optional{member.link->pingMs} : std::optional<s32>{};
        }
        return result;
    }

    void step() {
        const std::array pairs{std::pair{&host, &hostInputs}, std::pair{&first, &firstInputs},
                               std::pair{&second, &secondInputs}};
        for (const auto& [session, inputs] : pairs) {
            if (inputs->sampleReady()) {
                REQUIRE(inputs->sample(localCommands(*session, *inputs)));
            }
        }
        pump();
        for (const auto& [session, inputs] : pairs) {
            if (inputs->advance()) {
                REQUIRE(inputs->complete());
            }
        }
    }
    void pump() {
        for (s32 i = 0; i < 12; ++i) {
            for (auto* session : {&host, &first, &second}) {
                session->update(0);
                if (!session->nativeSetupPending()) {
                    continue;
                }
                confirmAgreedSetup(*session, game::GameConfig{}, {}, &offered());
            }
        }
    }
};
}
