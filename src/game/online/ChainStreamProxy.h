#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <vector>

#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"
#include "game/online/NativeRollbackDriver.h"
#include "game/rollback/InputJournal.h"

namespace gdl::game {
class ChainStreamProxy {
public:
    bool serve(MatchSession& match, const MatchSession::Resync& pending,
               const NativeRollbackDriver& driver, MatchSession::Time now);
    void reset();

private:
    struct Stream {
        u64 epoch = 0;
        u64 next = 1;
        u64 through = 0;
        MatchSession::Time updated{};
        f64 budget = 0;
        std::deque<JournalPacket::Chunk> ready;
        std::vector<JournalPacket::Chunk> tail;
        bool refill(const EpochInputJournal& journal, const MatchSession& match);
    };
    std::array<Stream, 5> m_streams;
};
}
