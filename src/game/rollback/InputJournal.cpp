#include "game/rollback/InputJournal.h"

#include <algorithm>
#include <bit>
#include <iterator>
#include <limits>
#include <utility>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

namespace gdl::game {
namespace {
constexpr u32 kMagic = fourcc("GDLJ");
constexpr u8 kLastFlag = 1;
constexpr u8 kDigestFlag = 2;
constexpr u8 kSeatMask = (1U << InputCommand::kSeats) - 1U;
constexpr usize kChunkBudget = JournalPacket::kMaxBytes - JournalPacket::Digest{}.size();
constexpr usize kMaxControlBytes = 5 + 12 + 12 + 2 + 4 + 2 + 12 + 2 + 2 + ConsoleAction::kMaxLine;
static_assert(EpochInputJournal::kMaxFrames * kMaxControlBytes <= std::numeric_limits<u32>::max());
static_assert(JournalPacket::kHeaderBytes + InputCommand::kSeats * (kMaxControlBytes + 2) <=
              kChunkBudget);

enum Field : u8 {
    Move = 1U << 0U,
    Aim = 1U << 1U,
    Held = 1U << 2U,
    Pressed = 1U << 3U,
    Hint = 1U << 4U,
    Flight = 1U << 5U,
    Shop = 1U << 6U,
    Console = 1U << 7U
};

constexpr u32 bits(f32 value) {
    return std::bit_cast<u32>(value);
}

u8 controls(const InputCommand& command) {
    u8 fields = 0;
    if (bits(command.direction.x) != 0 || bits(command.direction.y) != 0 ||
        bits(command.magnitude) != 0) {
        fields |= Move;
    }
    if (command.aimDirection) {
        fields |= Aim;
    }
    if (command.heldButtons != 0) {
        fields |= Held;
    }
    if (command.pressedButtons != 0) {
        fields |= Pressed;
    }
    if (command.hintTopic != 0) {
        fields |= Hint;
    }
    if (bits(command.consoleFlight.x) != 0 || bits(command.consoleFlight.y) != 0 ||
        bits(command.consoleFlight.z) != 0) {
        fields |= Flight;
    }
    if (command.shopOrder != 0) {
        fields |= Shop;
    }
    if (command.console) {
        fields |= Console;
    }
    return fields;
}

bool sameControls(const InputCommand& a, const InputCommand& b) {
    const Vec3 aimA = a.aimDirection.value_or(Vec3{0});
    const Vec3 aimB = b.aimDirection.value_or(Vec3{0});
    return a.grant == b.grant && bits(a.direction.x) == bits(b.direction.x) &&
           bits(a.direction.y) == bits(b.direction.y) && bits(a.magnitude) == bits(b.magnitude) &&
           a.aimDirection.has_value() == b.aimDirection.has_value() &&
           bits(aimA.x) == bits(aimB.x) && bits(aimA.y) == bits(aimB.y) &&
           bits(aimA.z) == bits(aimB.z) && a.heldButtons == b.heldButtons &&
           a.pressedButtons == b.pressedButtons && a.hintTopic == b.hintTopic &&
           a.hintRevision == b.hintRevision && a.shopOrder == b.shopOrder &&
           a.shopRow == b.shopRow && a.console == b.console &&
           bits(a.consoleFlight.x) == bits(b.consoleFlight.x) &&
           bits(a.consoleFlight.y) == bits(b.consoleFlight.y) &&
           bits(a.consoleFlight.z) == bits(b.consoleFlight.z);
}

usize runBytes(const InputCommand& command) {
    const auto fields = controls(command);
    return JournalPacket::kRunBytes + ((fields & Move) != 0 ? 12U : 0U) +
           ((fields & Aim) != 0 ? 12U : 0U) + ((fields & Held) != 0 ? 2U : 0U) +
           ((fields & Pressed) != 0 ? 4U : 0U) + ((fields & Hint) != 0 ? 2U : 0U) +
           ((fields & Flight) != 0 ? 12U : 0U) + ((fields & Shop) != 0 ? 2U : 0U) +
           (command.console ? 2 + command.console->line.size() : 0);
}

void writeControls(ByteWriter& out, const InputCommand& command) {
    const auto fields = controls(command);
    out.writeU32(command.grant);
    out.writeU8(fields);
    if ((fields & Move) != 0) {
        out.writeF32(command.direction.x);
        out.writeF32(command.direction.y);
        out.writeF32(command.magnitude);
    }
    if (command.aimDirection) {
        out.writeF32(command.aimDirection->x);
        out.writeF32(command.aimDirection->y);
        out.writeF32(command.aimDirection->z);
    }
    if ((fields & Held) != 0) {
        out.writeU16(static_cast<u16>(command.heldButtons));
    }
    if ((fields & Pressed) != 0) {
        out.writeU32(command.pressedButtons);
    }
    if ((fields & Hint) != 0) {
        out.writeU8(command.hintTopic);
        out.writeU8(command.hintRevision);
    }
    if ((fields & Flight) != 0) {
        out.writeF32(command.consoleFlight.x);
        out.writeF32(command.consoleFlight.y);
        out.writeF32(command.consoleFlight.z);
    }
    if ((fields & Shop) != 0) {
        out.writeU8(command.shopOrder);
        out.writeU8(command.shopRow);
    }
    if (command.console) {
        out.writeU8(static_cast<u8>(command.console->line.size()));
        out.writeU8(command.console->seat);
        out.writeString(command.console->line);
    }
}

InputCommand readControls(ByteReader& reader, u64 epoch, u8 seat, u64 tick) {
    InputCommand command;
    command.epoch = epoch;
    command.seat = seat;
    command.tick = tick;
    command.grant = reader.readU32();
    const auto fields = reader.readU8();
    if ((fields & Move) != 0) {
        command.direction.x = reader.readF32();
        command.direction.y = reader.readF32();
        command.magnitude = reader.readF32();
    }
    if ((fields & Aim) != 0) {
        command.aimDirection = Vec3{reader.readF32(), reader.readF32(), reader.readF32()};
    }
    if ((fields & Held) != 0) {
        command.heldButtons = reader.readU16();
    }
    if ((fields & Pressed) != 0) {
        command.pressedButtons = reader.readU32();
    }
    if ((fields & Hint) != 0) {
        command.hintTopic = reader.readU8();
        command.hintRevision = reader.readU8();
    }
    if ((fields & Flight) != 0) {
        command.consoleFlight = Vec3{reader.readF32(), reader.readF32(), reader.readF32()};
    }
    if ((fields & Shop) != 0) {
        command.shopOrder = reader.readU8();
        command.shopRow = reader.readU8();
    }
    if ((fields & Console) != 0) {
        const auto length = reader.readU8();
        const auto subject = reader.readU8();
        command.console = ConsoleAction{subject, reader.readString(length)};
    }
    if (controls(command) != fields) {
        throw FormatError("Invalid journal control flags");
    }
    return command;
}

usize seatCount(u8 seats) {
    return static_cast<usize>(std::popcount(seats));
}

bool validHeader(const JournalPacket::Chunk& chunk) {
    return chunk.epoch != 0 && chunk.firstTick != 0 && chunk.count != 0 &&
           chunk.count <= JournalPacket::kMaxTicks && chunk.seats != 0 &&
           (chunk.seats & ~kSeatMask) == 0 &&
           std::numeric_limits<u64>::max() - chunk.firstTick >= static_cast<u64>(chunk.count - 1);
}
}

bool EpochInputJournal::open(u64 epoch, const RollbackInputs::Owners& owners) {
    if (epoch == 0 || std::ranges::all_of(owners, [](u8 owner) { return owner == 0; }) ||
        std::ranges::any_of(owners, [](u8 owner) { return owner > InputCommand::kSeats; })) {
        return false;
    }
    clear();
    m_epoch = epoch;
    m_owners = owners;
    return true;
}

void EpochInputJournal::clear() {
    m_epoch = 0;
    m_through = 0;
    m_owners = {};
    m_seats = {};
}

usize EpochInputJournal::runCount() const {
    usize count = 0;
    for (const auto& seat : m_seats) {
        count += seat.runs.size();
    }
    return count;
}

bool EpochInputJournal::append(u64 tick, const JournalFrame& frame) {
    if (!opened() || tick != m_through + 1 || m_through >= kMaxFrames) {
        return false;
    }
    for (usize seat = 0; seat < frame.size(); ++seat) {
        const auto& command = frame[seat];
        if (m_owners[seat] == 0) {
            continue;
        }
        if (command.epoch != m_epoch || command.tick != tick || command.seat != seat ||
            !command.valid() || (command.hostOnly() && m_owners[seat] != 1)) {
            return false;
        }
    }
    for (usize seat = 0; seat < frame.size(); ++seat) {
        auto& stream = m_seats[seat];
        if (m_owners[seat] == 0 ||
            (!stream.runs.empty() && sameControls(stream.latest, frame[seat]))) {
            continue;
        }
        stream.runs.push_back({static_cast<u32>(tick), static_cast<u32>(stream.controls.size())});
        ByteWriter out(stream.controls);
        writeControls(out, frame[seat]);
        stream.latest = frame[seat];
    }
    m_through = tick;
    return true;
}

std::optional<JournalFrame> EpochInputJournal::frame(u64 tick) const {
    if (tick == 0 || tick > m_through) {
        return std::nullopt;
    }
    JournalFrame frame{};
    for (u8 seat = 0; seat < InputCommand::kSeats; ++seat) {
        if (m_owners[seat] == 0) {
            continue;
        }
        const auto& stream = m_seats[seat];
        if (tick >= stream.latest.tick) {
            frame[seat] = stream.latest;
            frame[seat].tick = tick;
        } else {
            const auto next = std::ranges::upper_bound(stream.runs, tick, {}, &Run::first);
            ByteReader reader(
                std::span<const u8>(stream.controls).subspan(std::prev(next)->offset));
            frame[seat] = readControls(reader, m_epoch, seat, tick);
        }
    }
    return frame;
}

bool JournalPacket::Chunk::valid() const {
    if (!validHeader(*this) || (!last && digest) || commands.size() != seatCount(seats) * count) {
        return false;
    }
    usize index = 0;
    for (u8 seat = 0; seat < InputCommand::kSeats; ++seat) {
        if ((seats & (1U << seat)) == 0) {
            continue;
        }
        for (u16 i = 0; i < count; ++i, ++index) {
            const auto& command = commands[index];
            if (command.epoch != epoch || command.tick != firstTick + i || command.seat != seat ||
                !command.valid()) {
                return false;
            }
        }
    }
    return true;
}

bool JournalPacket::recognizes(std::span<const u8> bytes) {
    return bytes.size() >= 4 && ByteReader(bytes).readU32() == kMagic;
}

std::optional<std::vector<u8>> JournalPacket::encode(const Chunk& chunk) {
    if (!chunk.valid()) {
        return std::nullopt;
    }
    std::vector<u8> bytes;
    bytes.reserve(kMaxBytes);
    ByteWriter out(bytes);
    out.writeU32(kMagic);
    out.writeU8(kVersion);
    out.writeU8(static_cast<u8>((chunk.last ? kLastFlag : 0) | (chunk.digest ? kDigestFlag : 0)));
    out.writeU8(chunk.seats);
    out.writeU8(0);
    out.writeU64(chunk.epoch);
    out.writeU64(chunk.firstTick);
    out.writeU16(chunk.count);
    out.writeU16(0);
    const auto budget = chunk.digest ? kChunkBudget : kMaxBytes;
    for (usize start = 0; start < chunk.commands.size(); start += chunk.count) {
        usize i = 0;
        while (i < chunk.count) {
            const auto& command = chunk.commands[start + i];
            if (bytes.size() + runBytes(command) > budget) {
                return std::nullopt;
            }
            usize run = 1;
            while (i + run < chunk.count &&
                   sameControls(chunk.commands[start + i + run], command)) {
                ++run;
            }
            writeControls(out, command);
            out.writeU16(static_cast<u16>(run));
            i += run;
        }
    }
    if (chunk.digest) {
        out.writeBytes(*chunk.digest);
    }
    return bytes;
}

std::optional<JournalPacket::Chunk> JournalPacket::decode(std::span<const u8> bytes) {
    if (bytes.size() < kHeaderBytes || bytes.size() > kMaxBytes || !recognizes(bytes)) {
        return std::nullopt;
    }
    try {
        ByteReader reader(bytes);
        reader.skip(4);
        if (reader.readU8() != kVersion) {
            return std::nullopt;
        }
        const u8 flags = reader.readU8();
        Chunk chunk;
        chunk.seats = reader.readU8();
        if (reader.readU8() != 0 || (flags & ~(kLastFlag | kDigestFlag)) != 0 ||
            flags == kDigestFlag) {
            return std::nullopt;
        }
        chunk.last = (flags & kLastFlag) != 0;
        chunk.epoch = reader.readU64();
        chunk.firstTick = reader.readU64();
        chunk.count = reader.readU16();
        if (reader.readU16() != 0 || !validHeader(chunk)) {
            return std::nullopt;
        }
        chunk.commands.reserve(seatCount(chunk.seats) * chunk.count);
        for (u8 seat = 0; seat < InputCommand::kSeats; ++seat) {
            if ((chunk.seats & (1U << seat)) == 0) {
                continue;
            }
            u16 covered = 0;
            while (covered < chunk.count) {
                auto command = readControls(reader, chunk.epoch, seat, chunk.firstTick + covered);
                const u16 run = reader.readU16();
                if (run == 0 || covered + run > chunk.count || !command.valid()) {
                    return std::nullopt;
                }
                for (u16 i = 0; i < run; ++i) {
                    command.tick = chunk.firstTick + covered + i;
                    chunk.commands.push_back(command);
                }
                covered = static_cast<u16>(covered + run);
            }
        }
        if ((flags & kDigestFlag) != 0) {
            auto& digest = chunk.digest.emplace();
            std::ranges::copy(reader.readBytes(digest.size()), digest.begin());
        }
        if (!reader.atEnd()) {
            return std::nullopt;
        }
        return chunk;
    } catch (const FormatError&) {
        return std::nullopt;
    }
}

std::vector<JournalPacket::Chunk> JournalPacket::chunks(const EpochInputJournal& journal,
                                                        u64 firstTick, u64 lastTick,
                                                        bool markLast) {
    std::vector<Chunk> result;
    if (!journal.opened() || firstTick == 0 || lastTick < firstTick ||
        lastTick > journal.through()) {
        return result;
    }
    u8 seats = 0;
    for (u8 seat = 0; seat < InputCommand::kSeats; ++seat) {
        if (journal.owners()[seat] != 0) {
            seats |= static_cast<u8>(1U << seat);
        }
    }
    std::array<std::vector<InputCommand>, InputCommand::kSeats> streams;
    for (u64 start = firstTick; start <= lastTick;) {
        usize bytes = kHeaderBytes;
        u16 count = 0;
        while (start + count <= lastTick && count < kMaxTicks) {
            auto frame = journal.frame(start + count);
            usize added = 0;
            for (usize seat = 0; seat < streams.size(); ++seat) {
                if (journal.owners()[seat] != 0 &&
                    (count == 0 || !sameControls(streams[seat].back(), (*frame)[seat]))) {
                    added += runBytes((*frame)[seat]);
                }
            }
            if (bytes + added > kChunkBudget) {
                break;
            }
            bytes += added;
            for (usize seat = 0; seat < streams.size(); ++seat) {
                if (journal.owners()[seat] != 0) {
                    streams[seat].push_back(std::move((*frame)[seat]));
                }
            }
            ++count;
        }
        Chunk chunk;
        chunk.epoch = journal.epoch();
        chunk.firstTick = start;
        chunk.count = count;
        chunk.seats = seats;
        chunk.last = markLast && start + count - 1 == lastTick;
        chunk.commands.reserve(seatCount(seats) * count);
        for (auto& stream : streams) {
            chunk.commands.insert(chunk.commands.end(), std::make_move_iterator(stream.begin()),
                                  std::make_move_iterator(stream.end()));
            stream.clear();
        }
        result.push_back(std::move(chunk));
        start += count;
    }
    return result;
}

std::vector<JournalPacket::Chunk>
JournalPacket::tailChunks(u64 epoch, std::vector<InputCommand> commands, bool markLast) {
    std::vector<Chunk> result;
    std::erase_if(commands, [epoch](const InputCommand& command) {
        return command.epoch != epoch || !command.valid() || command.tick == 0;
    });
    std::ranges::sort(commands, [](const InputCommand& a, const InputCommand& b) {
        return a.seat != b.seat ? a.seat < b.seat : a.tick < b.tick;
    });
    usize start = 0;
    while (start < commands.size()) {
        usize end = start + 1;
        usize bytes = kHeaderBytes + runBytes(commands[start]);
        while (end < commands.size() && end - start < kMaxTicks &&
               commands[end].seat == commands[start].seat &&
               commands[end].tick == commands[end - 1].tick + 1) {
            const usize added =
                sameControls(commands[end], commands[end - 1]) ? 0 : runBytes(commands[end]);
            if (bytes + added > kChunkBudget) {
                break;
            }
            bytes += added;
            ++end;
        }
        Chunk chunk;
        chunk.epoch = epoch;
        chunk.firstTick = commands[start].tick;
        chunk.count = static_cast<u16>(end - start);
        chunk.seats = static_cast<u8>(1U << commands[start].seat);
        chunk.commands.assign(commands.begin() + static_cast<std::ptrdiff_t>(start),
                              commands.begin() + static_cast<std::ptrdiff_t>(end));
        result.push_back(std::move(chunk));
        start = end;
    }
    if (markLast && !result.empty()) {
        result.back().last = true;
    }
    return result;
}

} // namespace gdl::game
