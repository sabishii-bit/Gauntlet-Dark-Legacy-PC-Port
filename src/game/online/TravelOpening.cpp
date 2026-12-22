#include "game/online/TravelOpening.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "engine/core/Error.h"
#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

#include "game/players/TurboMeter.h"
#include "game/rollback/BitSet8.h"

namespace gdl::game {
namespace {
constexpr u8 kVersion = 1;
constexpr u8 kArriving = 1;
constexpr u8 kPosition = 2;
constexpr u8 kYaw = 4;
constexpr u8 kBeaten = 8;
constexpr u8 kReturn = 16;
constexpr u8 kFallen = 1;
constexpr u8 kCheckpoint = 2;
constexpr u8 kGod = 4;
constexpr u8 kNoTarget = 8;
constexpr u8 kNoclip = 16;
constexpr u8 kHelpCount = 151;

bool valid(const PlayOptions& options, f32 stopTimeTotal) {
    const auto coordinate = [](f32 value) {
        return std::isfinite(value) && std::abs(value) <= 65536;
    };
    return options.welcome == false && options.gatewayScroll && !options.partyCount &&
           options.items.empty() && std::isfinite(stopTimeTotal) && stopTimeTotal >= 0 &&
           stopTimeTotal <= 1'000'000 && options.arrivalWorld <= LevelRef::kTowerRealm &&
           (!options.position ||
            (coordinate(options.position->x) && coordinate(options.position->y) &&
             coordinate(options.position->z))) &&
           (!options.yaw || coordinate(*options.yaw)) &&
           (!options.beaten ||
            (options.beaten->realm >= 0 && options.beaten->realm < LevelRef::kSecretRealm &&
             options.beaten->level >= 0 && options.beaten->level < 32));
}

bool valid(const PartyMember& member) {
    const auto& entry = member.resultsCheckpoint;
    const auto& heard = member.helpHeard;
    return member.player >= 0 && member.player < static_cast<s32>(PlayOptions::kSeats) &&
           std::isfinite(member.turbo) && member.turbo >= 0 && member.turbo <= TurboMeter::kFull &&
           (!entry || (entry->gold >= 0 && entry->gold <= 1'000'000 && entry->experience >= 0 &&
                       entry->experience <= 1'000'000'000 && entry->kills >= 0 &&
                       entry->kills <= 1'000'000)) &&
           heard.size() <= kHelpCount && std::ranges::is_sorted(heard) &&
           std::ranges::adjacent_find(heard) == heard.end() &&
           (heard.empty() || (heard.front() >= 0 && heard.back() < kHelpCount));
}

void writeMember(ByteWriter& writer, const PartyMember& member, ConsoleCheats cheats) {
    writer.writeU8(static_cast<u8>(member.player));
    writer.writeU8(static_cast<u8>((member.fallen ? kFallen : 0) |
                                   (member.resultsCheckpoint ? kCheckpoint : 0) |
                                   (cheats.god ? kGod : 0) | (cheats.noTarget ? kNoTarget : 0) |
                                   (cheats.noclip ? kNoclip : 0)));
    writer.writeF32(member.turbo);
    if (const auto& totals = member.resultsCheckpoint) {
        writer.writeS32(totals->gold);
        writer.writeS32(totals->experience);
        writer.writeS32(totals->kills);
    }
    writer.writeU8(static_cast<u8>(member.helpHeard.size()));
    for (const auto message : member.helpHeard) {
        writer.writeU8(static_cast<u8>(message));
    }
}

bool readMember(ByteReader& reader, PartyMember& member, ConsoleCheats& cheats) {
    const u8 flags = reader.readU8();
    if (flags > (kFallen | kCheckpoint | kGod | kNoTarget | kNoclip)) {
        return false;
    }
    member.fallen = (flags & kFallen) != 0;
    cheats = {(flags & kGod) != 0, (flags & kNoTarget) != 0, (flags & kNoclip) != 0};
    member.turbo = reader.readF32();
    if ((flags & kCheckpoint) != 0) {
        member.resultsCheckpoint =
            LevelResults::Checkpoint{reader.readS32(), reader.readS32(), reader.readS32()};
    }
    const auto messages = reader.readBytes(reader.readU8());
    member.helpHeard.assign(messages.begin(), messages.end());
    return valid(member);
}
}

std::optional<std::vector<u8>> TravelOpening::encode(u64 epoch, u32 scene,
                                                     std::span<const PartyMember> continuing,
                                                     const PlayOptions& options, f32 stopTimeTotal,
                                                     const ExpansionStages::Arrival& arrival) {
    if (epoch == 0 || scene == 0 || scene > 65535 || continuing.empty() ||
        continuing.size() > PlayOptions::kSeats || !valid(options, stopTimeTotal) ||
        !arrival.validFor(scene)) {
        return std::nullopt;
    }
    std::vector<u8> bytes;
    ByteWriter writer(bytes);
    writer.writeU8(kVersion);
    writer.writeU64(epoch);
    writer.writeU32(scene);
    writer.writeF32(stopTimeTotal);
    writer.writeU8(static_cast<u8>(options.arrivalWorld));
    writer.writeU8(static_cast<u8>((options.arriving ? kArriving : 0) |
                                   (options.position ? kPosition : 0) | (options.yaw ? kYaw : 0) |
                                   (options.beaten ? kBeaten : 0) |
                                   (arrival.from != 0 ? kReturn : 0)));
    if (arrival.from != 0) {
        writer.writeU32(arrival.from);
        writer.writeU64(arrival.obelisks);
        writer.writeU64(arrival.runestones);
        writer.writeU64(arrival.shards);
        writer.writeU8(arrival.ending ? 1 : 0);
    }
    if (options.position) {
        writer.writeF32(options.position->x);
        writer.writeF32(options.position->y);
        writer.writeF32(options.position->z);
    }
    if (options.yaw) {
        writer.writeF32(*options.yaw);
    }
    if (options.beaten) {
        writer.writeS32(options.beaten->realm);
        writer.writeS32(options.beaten->level);
    }
    writer.writeU8(static_cast<u8>(continuing.size()));
    SeatSet seen;
    for (const auto& member : continuing) {
        const auto seat = static_cast<usize>(member.player);
        if (!valid(member) || seen.contains(seat)) {
            return std::nullopt;
        }
        seen.insert(seat);
        writeMember(writer, member, options.consoleCheats[seat]);
    }
    if (bytes.size() > kMaxBytes) {
        return std::nullopt;
    }
    return bytes;
}

std::optional<std::vector<u8>> TravelOpening::record(const MatchContext& context,
                                                     const StageOpeningBuilder::Opening& opening) {
    auto options = opening.options;
    const auto welcome = options.welcome;
    const auto gateway = options.gatewayScroll;
    const auto count = options.partyCount;
    options.welcome = false;
    options.gatewayScroll = true;
    options.partyCount.reset();
    if (!context.valid() || (count && (*count < 1 || *count > 4))) {
        return {};
    }
    const auto transient = encode(context.epoch, context.scene, opening.members, options,
                                  opening.stopTimeTotal, opening.arrival);
    if (!transient) {
        return {};
    }
    std::vector<u8> bytes;
    ByteWriter out(bytes);
    out.writeU8(welcome ? (*welcome ? 2 : 1) : 0);
    out.writeU8(gateway ? 1 : 0);
    out.writeU8(static_cast<u8>(count.value_or(0)));
    for (usize seat = 0; seat < context.owners.size(); ++seat) {
        if (context.owners[seat] == 0) {
            continue;
        }
        const auto member =
            std::ranges::find(opening.members, static_cast<s32>(seat), &PartyMember::player);
        if (member == opening.members.end()) {
            return {};
        }
        const auto profile = CharacterProfile::capture(member->save);
        if (!profile) {
            return {};
        }
        const auto part = CharacterProfilePacket::encode(*profile);
        if (!part) {
            return {};
        }
        out.writeU16(static_cast<u16>(part->size()));
        out.writeBytes(*part);
    }
    out.writeBytes(*transient);
    return bytes;
}

std::optional<StageOpeningBuilder::Opening> TravelOpening::replay(std::span<const u8> bytes,
                                                                  const MatchContext& context,
                                                                  const LevelRef& level) {
    try {
        ByteReader in(bytes);
        const auto welcome = in.readU8();
        const auto gateway = in.readU8();
        const auto count = in.readU8();
        if (welcome > 2 || gateway > 1 || count > 4) {
            return {};
        }
        MatchParty profiles;
        for (usize seat = 0; seat < context.owners.size(); ++seat) {
            if (context.owners[seat] != 0) {
                profiles[seat] = CharacterProfilePacket::decode(in.readBytes(in.readU16()));
                if (!profiles[seat]) {
                    return {};
                }
            }
        }
        auto result = decode(in.readBytes(in.remaining()), context, 0, level, profiles);
        if (result) {
            result->options.welcome =
                welcome != 0 ? std::optional<bool>{welcome == 2} : std::nullopt;
            result->options.gatewayScroll = gateway != 0;
            if (count != 0) {
                result->options.partyCount = count;
            }
        }
        return result;
    } catch (const FormatError&) {
        return {};
    }
}
bool TravelOpening::appendArrivals(std::vector<PartyMember>& members, const MatchParty& profiles) {
    SeatSet present;
    for (const auto& member : members) {
        const auto seat = static_cast<usize>(member.player);
        if (seat >= profiles.size() || !profiles[seat] || present.contains(seat)) {
            return false;
        }
        present.insert(seat);
    }
    for (usize seat = 0; seat < profiles.size(); ++seat) {
        if (profiles[seat] && !present.contains(seat)) {
            if (!profiles[seat]->valid()) {
                return false;
            }
            members.push_back({static_cast<s32>(seat), profiles[seat]->gameplayCopy()});
        }
    }
    return true;
}

std::optional<StageOpeningBuilder::Opening>
TravelOpening::decode(std::span<const u8> bytes, const MatchContext& context, u8 joiningPeer,
                      const LevelRef& level, const MatchParty& profiles) {
    if (bytes.size() > kMaxBytes || level.isSecret() || !context.valid() ||
        (joiningPeer != 0 && (context.transition != MatchTransition::Travel || joiningPeer <= 1 ||
                              !MatchContext::belongs(context.owners, joiningPeer)))) {
        return std::nullopt;
    }
    for (usize seat = 0; seat < profiles.size(); ++seat) {
        if (profiles[seat].has_value() != (context.owners[seat] != 0)) {
            return std::nullopt;
        }
    }
    try {
        ByteReader reader(bytes);
        if (reader.readU8() != kVersion || reader.readU64() != context.epoch ||
            reader.readU32() != context.scene) {
            return std::nullopt;
        }
        StageOpeningBuilder::Opening result;
        result.stage = level;
        result.stopTimeTotal = reader.readF32();
        auto& options = result.options;
        options.welcome = false;
        options.arrivalWorld = reader.readU8();
        const u8 flags = reader.readU8();
        if (flags > (kArriving | kPosition | kYaw | kBeaten | kReturn)) {
            return std::nullopt;
        }
        if ((flags & kReturn) != 0) {
            auto& visit = result.arrival;
            visit.from = reader.readU32();
            visit.obelisks = reader.readU64();
            visit.runestones = reader.readU64();
            visit.shards = reader.readU64();
            const u8 ending = reader.readU8();
            visit.ending = ending != 0;
            if (visit.from == 0 || ending > 1 || !visit.validFor(context.scene) ||
                ExpansionStages::sceneId(level) != context.scene) {
                return std::nullopt;
            }
        }
        options.arriving = (flags & kArriving) != 0;
        if ((flags & kPosition) != 0) {
            options.position = Vec3{reader.readF32(), reader.readF32(), reader.readF32()};
        }
        if ((flags & kYaw) != 0) {
            options.yaw = reader.readF32();
        }
        if ((flags & kBeaten) != 0) {
            options.beaten = LevelBeaten{reader.readS32(), reader.readS32()};
        }
        const u8 count = reader.readU8();
        if (count == 0 || count > profiles.size() || !valid(options, result.stopTimeTotal)) {
            return std::nullopt;
        }
        SeatSet seen;
        for (usize index = 0; index < count; ++index) {
            const u8 seat = reader.readU8();
            if (seat >= profiles.size() || seen.contains(seat) || !profiles[seat] ||
                !profiles[seat]->valid() || context.owners[seat] == joiningPeer) {
                return std::nullopt;
            }
            seen.insert(seat);
            PartyMember member{seat, profiles[seat]->gameplayCopy()};
            if (!readMember(reader, member, options.consoleCheats[seat])) {
                return std::nullopt;
            }
            result.members.push_back(std::move(member));
        }
        if (!reader.atEnd() ||
            !seen.includes(MatchContext::seatsOf(context.owners, joiningPeer != 0 ? 1 : 0)) ||
            !appendArrivals(result.members, profiles)) {
            return std::nullopt;
        }
        return result;
    } catch (const FormatError&) {
        return std::nullopt;
    }
}

}
