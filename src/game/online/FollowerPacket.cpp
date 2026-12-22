#include "game/online/FollowerPacket.h"

#include <algorithm>
#include <array>
#include <bit>

#include <lz4.h>

#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

namespace gdl::game {
namespace {
constexpr usize kHeader = 19;
constexpr usize kMaxPayload = PacketTransport::kMaxPacketBytes - 4;
constexpr usize kMaxBody = kMaxPayload - kHeader;
}

FollowerPacket::Bytes FollowerPacket::encode() const {
    if (epoch == 0 || body.size() > kMaxBody || tick > EpochInputJournal::kMaxFrames) {
        return {};
    }
    Bytes bytes;
    ByteWriter out(bytes);
    out.writeU8(static_cast<u8>(kind));
    out.writeU64(epoch);
    out.writeU64(tick);
    out.writeU16(static_cast<u16>(body.size()));
    if (body.size() > 48) {
        std::array<char, kMaxBody> dest{};
        const auto size =
            LZ4_compress_default(std::bit_cast<const char*>(body.data()), dest.data(),
                                 static_cast<int>(body.size()), static_cast<int>(dest.size()));
        if (size > 0 && static_cast<usize>(size) < body.size()) {
            bytes.insert(bytes.end(), dest.begin(), dest.begin() + size);
            return bytes;
        }
    }
    out.writeBytes(body);
    return bytes;
}

std::optional<FollowerPacket> FollowerPacket::decode(std::span<const u8> bytes) {
    if (bytes.size() < kHeader || bytes.size() > kMaxPayload) {
        return {};
    }
    ByteReader in(bytes);
    FollowerPacket result;
    result.kind = static_cast<Kind>(in.readU8());
    result.epoch = in.readU64();
    result.tick = in.readU64();
    const usize length = in.readU16();
    if (result.kind > Kind::Head || result.epoch == 0 ||
        result.tick > EpochInputJournal::kMaxFrames || length > kMaxBody ||
        length < in.remaining()) {
        return {};
    }
    const auto payload = bytes.subspan(kHeader);
    if (length == payload.size()) {
        result.body.assign(payload.begin(), payload.end());
    } else {
        result.body.resize(length);
        if (payload.empty() ||
            LZ4_decompress_safe(std::bit_cast<const char*>(payload.data()),
                                std::bit_cast<char*>(result.body.data()),
                                static_cast<int>(payload.size()),
                                static_cast<int>(length)) != static_cast<int>(length)) {
            return {};
        }
    }
    return result;
}

bool FollowerPacket::append(EpochInputJournal& journal, std::span<const u8> body) {
    const auto chunk = JournalPacket::decode(body);
    if (!chunk || chunk->last || chunk->epoch != journal.epoch() ||
        chunk->firstTick != journal.through() + 1 ||
        chunk->count > MatchSession::kNativeAgreementPeriod ||
        chunk->seats != MatchContext::seatsOf(journal.owners()).bits()) {
        return false;
    }
    for (usize i = 0; i < chunk->count; ++i) {
        JournalFrame frame{};
        for (usize j = i; j < chunk->commands.size(); j += chunk->count) {
            const auto& cmd = chunk->commands[j];
            frame[cmd.seat] = cmd;
        }
        if (!journal.append(chunk->firstTick + i, frame)) {
            return false;
        }
    }
    return true;
}

bool FollowerPacket::frames(std::deque<Bytes>& queue, const EpochInputJournal& journal, u64 first,
                            u64 through) {
    if (first > through || through - first >= MatchSession::kNativeAgreementPeriod) {
        return false;
    }
    const auto chunks = JournalPacket::chunks(journal, first, through, false);
    for (const auto& chunk : chunks) {
        auto bytes = JournalPacket::encode(chunk);
        if (!bytes || bytes->size() > kMaxBody) {
            return false;
        }
        queue.push_back(
            FollowerPacket{Kind::Frames, journal.epoch(), chunk.firstTick, std::move(*bytes)}
                .encode());
    }
    return !chunks.empty();
}
}
