#pragma once

#include <deque>
#include <set>
#include <string>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

#include "game/netplay/OnlineSession.h"

namespace gdl::game {
struct OnlineSession::NativeBootstrap {
    struct JoinBootstrapMediator {
        std::string scope;
        std::string digest;
        bool sealed = false;
        bool committed = false;
        usize profiles = 0;
        MatchParty party;
        std::deque<std::vector<u8>> outgoing;
        f64 elapsed = 0;
    };
    std::map<Connection, JoinBootstrapMediator> joins;
    u64 startRevision = 0;
    std::vector<u8> opening;
    bool sentProfiles = false;
    bool gotOpening = false;
    std::set<Connection> admitted;
    NativeIdentity local;
    std::optional<NativeRules> hostRules;
    std::optional<NativeContract> contract;
    std::string scope;
    std::string localSetup;
    std::string sealedSetup;
    std::set<Connection> acknowledged;
    bool acknowledgmentQueued = false;
    bool committed = false;
    std::vector<PacketTransport::Event> early;
    struct Delivery {
        Connection connection;
        std::vector<u8> bytes;
    };
    std::deque<Delivery> outgoing;
};

namespace session_wire {
constexpr u32 kNativeMagic = fourcc("GDNB");
constexpr u32 kJoinRequest = fourcc("GDJR");
constexpr u32 kJoinOpening = fourcc("GDJO");
constexpr u32 kFollow = fourcc("GDJF");
constexpr u8 kNativeVersion = 3;
constexpr u8 kNativeInitialization = 1; // canonical NativePlaySetup initialization
constexpr u8 kNativeInputMode = 2;      // native rollback with redundant authenticated inputs
constexpr usize kNativeQueue = 12;      // offer, seal and commit for at most three guests
enum class NativeKind : u8 { Offer, Seal, Acknowledge, Commit, JoinOffer };

struct NativeMessage {
    NativeKind kind;
    std::string scope;
    std::optional<OnlineSession::NativeContract> contract;
    std::string setup;
    u64 revision = 0;
};

bool digest(const std::string& value);
bool text(const std::string& value, usize limit);
void string(ByteWriter& out, std::string_view value);
std::string roomDigest(const RoomSnapshot& room);
bool nativePacket(std::span<const u8> bytes);
std::optional<NativeMessage> decodeNative(std::span<const u8> bytes);
std::vector<u8> nativeBytes(NativeKind kind, const std::string& scope,
                            const OnlineSession::NativeContract& contract,
                            const std::string& setup = {}, u64 revision = 0);
}
}
