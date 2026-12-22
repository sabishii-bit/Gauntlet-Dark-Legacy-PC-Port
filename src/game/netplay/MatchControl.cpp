#include <algorithm>

#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

#include "game/netplay/MatchSession.h"

namespace gdl::game {
namespace {
constexpr u32 kMagic = fourcc("GDLT");
}

bool MatchContext::validOwners(const MatchOwners& owners) {
    return std::ranges::all_of(owners, [](u8 peer) { return peer <= 4; }) &&
           std::ranges::find(owners, 1) != owners.end();
}
bool MatchContext::belongs(const MatchOwners& owners, u8 peer) {
    return peer != 0 && std::ranges::find(owners, peer) != owners.end();
}

SeatSet MatchContext::seatsOf(const MatchOwners& owners, u8 peer) {
    SeatSet seats;
    for (usize seat = 0; seat < owners.size(); ++seat) {
        if (owners[seat] != 0 && (peer == 0 || owners[seat] == peer)) {
            seats.insert(seat);
        }
    }
    return seats;
}

bool MatchContext::checkpointed(MatchTransition transition) {
    return admitsMembers(transition) || transition == MatchTransition::Shop ||
           transition == MatchTransition::SecretEnter ||
           transition == MatchTransition::SecretReturn;
}
bool MatchContext::admitsMembers(MatchTransition transition) {
    return transition == MatchTransition::Travel || transition == MatchTransition::Regroup;
}
bool MatchContext::hasEntryMovie(MatchTransition transition) {
    return transition == MatchTransition::Start || transition == MatchTransition::Travel;
}

bool MatchContext::valid() const {
    if (epoch == 0 || scene == 0 || scene > 65535 || tickRate != 60 ||
        inputLead > RollbackInputs::kMaxDelay || transition == MatchTransition::Resume ||
        transition > MatchTransition::Regroup || !MatchContext::validOwners(owners) ||
        (transition == MatchTransition::Regroup && sourceTick == 0) ||
        (challengeWon && transition != MatchTransition::SecretReturn)) {
        return false;
    }
    const bool fenced = MatchContext::checkpointed(transition);
    if (fenced ? (sourceEpoch == 0 || sourceEpoch != epoch - 1)
               : (sourceEpoch != 0 || sourceTick != 0)) {
        return false;
    }
    for (usize seat = 0; seat < owners.size(); ++seat) {
        if ((owners[seat] != 0) != (grants[seat] != 0)) {
            return false;
        }
    }
    return true;
}
bool MatchControl::valid() const {
    const bool vote = kind == MatchControlKind::MovieSkipVote;
    const bool resync = kind == MatchControlKind::Resync;
    const bool done = kind == MatchControlKind::ResyncDone;
    const bool drop = kind == MatchControlKind::Drop;
    constexpr auto kGuests = PeerSet::fromBits(0b11100);
    if ((resyncTick != 0) != (resync || drop) || resyncPeers.empty() == (resync || done || drop) ||
        (resync && resyncTick % MatchSession::kNativeAgreementPeriod != 0) ||
        !kGuests.includes(resyncPeers) || ((done || drop) && resyncPeers.count() != 1)) {
        return false;
    }
    return context.valid() && static_cast<u8>(kind) <= 9 && static_cast<u8>(stop) <= 4 &&
           (((kind == MatchControlKind::Stop) == (stop != MatchStop::None)) ||
            (drop && stop == MatchStop::TransportFailure)) &&
           vote == !movieSkipVotes.empty() &&
           MatchContext::seatsOf(context.owners).includes(movieSkipVotes) &&
           (!vote || MatchContext::hasEntryMovie(context.transition)) &&
           kind != MatchControlKind::Pause && kind != MatchControlKind::RequestPause;
}

bool MatchControlPacket::recognizes(std::span<const u8> bytes) {
    return bytes.size() >= 4 && ByteReader(bytes).readU32() == kMagic;
}

std::optional<std::vector<u8>> MatchControlPacket::encode(const MatchControl& control) {
    if (!control.valid()) {
        return std::nullopt;
    }
    std::vector<u8> bytes;
    bytes.reserve(kBytes);
    ByteWriter out(bytes);
    out.writeU32(kMagic);
    out.writeU8(kVersion);
    out.writeU8(static_cast<u8>(control.kind));
    out.writeU8(static_cast<u8>(control.stop));
    out.writeU8(control.movieSkipVotes.bits());
    const auto& context = control.context;
    out.writeU64(context.epoch);
    out.writeU32(context.scene);
    out.writeU16(context.tickRate);
    out.writeU8(context.inputLead);
    out.writeU8(static_cast<u8>(context.transition));
    out.writeBytes(context.owners);
    for (const auto grant : context.grants) {
        out.writeU32(grant);
    }
    out.writeU32(static_cast<u32>(context.challengeWon) | (u32{control.resyncPeers.bits()} << 8U));
    out.writeU64(context.sourceEpoch);
    out.writeU64(context.sourceTick);
    out.writeU64(control.resyncTick);
    return bytes;
}
std::optional<MatchControl> MatchControlPacket::decode(std::span<const u8> bytes) {
    if (bytes.size() != kBytes) {
        return std::nullopt;
    }
    ByteReader reader(bytes);
    if (reader.readU32() != kMagic || reader.readU8() != kVersion) {
        return std::nullopt;
    }
    MatchControl control;
    control.kind = static_cast<MatchControlKind>(reader.readU8());
    control.stop = static_cast<MatchStop>(reader.readU8());
    control.movieSkipVotes = SeatSet::fromBits(reader.readU8());
    auto& context = control.context;
    context.epoch = reader.readU64();
    context.scene = reader.readU32();
    context.tickRate = reader.readU16();
    context.inputLead = reader.readU8();
    context.transition = static_cast<MatchTransition>(reader.readU8());
    for (auto& owner : context.owners) {
        owner = reader.readU8();
    }
    for (auto& grant : context.grants) {
        grant = reader.readU32();
    }
    const auto flags = reader.readU32();
    const auto challengeWon = flags & 0xFFU;
    if (challengeWon > 1 || (flags >> 16U) != 0) {
        return std::nullopt;
    }
    context.challengeWon = challengeWon != 0;
    control.resyncPeers = PeerSet::fromBits(static_cast<u8>(flags >> 8U));
    context.sourceEpoch = reader.readU64();
    context.sourceTick = reader.readU64();
    control.resyncTick = reader.readU64();
    return control.valid() ? std::optional{control} : std::nullopt;
}
}
