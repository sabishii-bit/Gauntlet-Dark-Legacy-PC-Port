#include "game/online/ChainStreamProxy.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include "engine/core/Log.h"

namespace gdl::game {
namespace {
constexpr u64 kBatchTicks = 240;
constexpr f64 kBytesPerSecond = 128 * 1024;
constexpr f64 kBurst = 8 * 1024;
constexpr usize kQueuedPackets = 8;
}

void ChainStreamProxy::reset() {
    for (auto& stream : m_streams) {
        if (stream.epoch != 0) {
            stream = {};
        }
    }
}

bool ChainStreamProxy::Stream::refill(const EpochInputJournal& journal, const MatchSession& match) {
    if (next > through) {
        return false;
    }
    const u64 end = std::min(through, next + kBatchTicks - 1);
    auto batch = JournalPacket::chunks(journal, next, end, false);
    if (batch.empty()) {
        return false;
    }
    for (auto& chunk : batch) {
        ready.push_back(std::move(chunk));
    }
    next = end + 1;
    if (end == through) {
        for (auto& chunk : tail) {
            ready.push_back(std::move(chunk));
        }
        tail.clear();
        ready.back().last = true;
        ready.back().digest = match.recentDigest(through);
        return ready.back().digest.has_value();
    }
    return true;
}

bool ChainStreamProxy::serve(MatchSession& match, const MatchSession::Resync& pending,
                             const NativeRollbackDriver& driver, MatchSession::Time now) {
    const auto& journal = driver.journal();
    if (journal.epoch() != match.context().epoch || pending.tick > journal.through()) {
        return false;
    }
    for (usize index = 2; index < m_streams.size(); ++index) {
        const auto peer = static_cast<u8>(index);
        auto& stream = m_streams[index];
        if (!pending.peers.contains(peer)) {
            if (stream.epoch != 0) {
                stream = {};
            }
            continue;
        }
        if (stream.epoch != journal.epoch() || stream.through != pending.tick) {
            stream = {};
            stream.epoch = journal.epoch();
            stream.through = pending.tick;
            stream.updated = now;
            stream.budget = kBurst;
            const auto after = driver.actualInputsAfter(pending.tick);
            stream.tail = JournalPacket::tailChunks(stream.epoch, after, true);
            if (!after.empty() && stream.tail.empty()) {
                return false;
            }
        }
        if (now > stream.updated) {
            const auto elapsed = std::chrono::duration<f64>(now - stream.updated).count();
            stream.budget = std::min(kBurst, stream.budget + elapsed * kBytesPerSecond);
            stream.updated = now;
        }
        for (usize queued = match.queuedJournal(peer); queued < kQueuedPackets; ++queued) {
            if (stream.ready.empty() && !stream.refill(journal, match)) {
                return false;
            }
            const auto& chunk = stream.ready.front();
            const auto encoded = JournalPacket::encode(chunk);
            if (!encoded) {
                return false;
            }
            const auto size = static_cast<f64>(encoded->size());
            if (size > stream.budget) {
                break;
            }
            if (!match.queueJournal(peer, chunk)) {
                return false;
            }
            stream.budget -= size;
            if (chunk.last) {
                if (!match.journalQueued(peer)) {
                    return false;
                }
                log::info("Native online resync: queued through tick {} for peer {}", pending.tick,
                          peer);
                stream = {};
                break;
            }
            stream.ready.pop_front();
        }
    }
    return true;
}
}
