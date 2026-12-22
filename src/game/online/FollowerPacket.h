#pragma once

#include <deque>
#include <optional>
#include <span>
#include <vector>

#include "game/netplay/MatchSession.h"

namespace gdl::game {
struct FollowerPacket {
    enum class Kind : u8 {
        Segment,
        Opening,
        Drop,
        Frames,
        Digest,
        Terminal,
        Progress,
        Verdict,
        Head
    };
    using Bytes = std::vector<u8>;
    static constexpr usize kOpeningLimit = 8192;
    static constexpr usize kFragment = 1150;
    static constexpr u64 kAhead = 3600;
    Kind kind{};
    u64 epoch = 0;
    u64 tick = 0;
    Bytes body;

    Bytes encode() const;
    static std::optional<FollowerPacket> decode(std::span<const u8> bytes);
    static bool append(EpochInputJournal& journal, std::span<const u8> body);
    static bool frames(std::deque<Bytes>& queue, const EpochInputJournal& journal, u64 first,
                       u64 through);
};
}
