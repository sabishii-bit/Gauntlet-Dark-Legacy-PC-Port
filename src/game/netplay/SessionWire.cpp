#include "game/netplay/SessionWire.h"

#include <algorithm>
#include <utility>

#include "engine/io/Sha256.h"

namespace gdl::game::session_wire {
/** The native contract's rule byte, a bit each. */
constexpr u8 kRuleAutoMelee = 0x1;
constexpr u8 kRuleAutoActivateItems = 0x2;
constexpr u8 kRuleExpandedShop = 0x4;
constexpr u8 kRuleAutoAim = 0x8;
constexpr u8 kRuleMask = kRuleAutoMelee | kRuleAutoActivateItems | kRuleExpandedShop | kRuleAutoAim;

bool digest(const std::string& value) {
    return value.size() == 64 && std::ranges::all_of(value, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
bool text(const std::string& value, usize limit) {
    return !value.empty() && value.size() <= limit &&
           std::ranges::all_of(value, [](unsigned char c) { return c >= 32 && c <= 126; });
}
/** A bootstrap string: its length as a u32, then its characters. */
void string(ByteWriter& out, std::string_view value) {
    out.writeU32(static_cast<u32>(value.size()));
    out.writeString(value);
}
std::string string(ByteReader& reader, usize limit) {
    const usize size = reader.readU32();
    if (size == 0 || size > limit) {
        throw FormatError("invalid native bootstrap string length");
    }
    return reader.readString(size);
}
std::string roomDigest(const RoomSnapshot& room) {
    // Canonical admitted roster order, not JSON ordering or local socket IDs.
    // Readiness is intentionally excluded: it changes without a new revision.
    std::vector<u8> bytes;
    ByteWriter out(bytes);
    string(out, "gdl-native-room-v3");
    string(out, room.code);
    string(out, room.hostEndpointId);
    out.writeU64(room.revision);
    out.writeU8(room.settings.maxPlayers);
    out.writeU8(room.settings.difficulty);
    out.writeU8(room.settings.friendlyFire);
    out.writeU8(room.settings.camera);
    out.writeU8(room.settings.mechanics);
    out.writeU8(room.settings.expansions);
    out.writeU8(static_cast<u8>(room.members.size()));
    for (const auto& row : room.members) {
        string(out, row.endpointId);
        out.writeU8(static_cast<u8>(row.seats.size()));
        out.writeBytes(row.seats);
    }
    Sha256 hash;
    hash.update(bytes);
    return hash.hex();
}
bool nativePacket(std::span<const u8> bytes) {
    return bytes.size() >= 4 && readU32LE(bytes, 0) == kNativeMagic;
}
std::optional<NativeMessage> decodeNative(std::span<const u8> bytes) {
    if (bytes.size() < 72 || bytes.size() > OnlineSession::kNativePacketBytes) {
        return std::nullopt;
    }
    try {
        ByteReader reader(bytes);
        if (reader.readU32() != kNativeMagic || reader.readU8() != kNativeVersion) {
            return std::nullopt;
        }
        const auto kind = reader.readU8();
        if (kind > static_cast<u8>(NativeKind::JoinOffer) || reader.readU8() != kNativeInputMode ||
            reader.readU8() != 0) {
            return std::nullopt;
        }
        NativeMessage result{static_cast<NativeKind>(kind), reader.readString(64), {}, {}};
        if (!digest(result.scope)) {
            return std::nullopt;
        }
        if (result.kind == NativeKind::JoinOffer) {
            result.revision = reader.readU64();
            if (result.revision == 0) {
                return std::nullopt;
            }
        }
        if (result.kind == NativeKind::Offer || result.kind == NativeKind::JoinOffer) {
            OnlineSession::NativeContract contract;
            contract.rules.scene = reader.readU32();
            const u8 flags = reader.readU8();
            contract.rules.startupDelay = reader.readU8();
            if ((flags & ~kRuleMask) != 0 || reader.readU8() != kNativeInitialization ||
                reader.readU8() != 0) {
                return std::nullopt;
            }
            contract.rules.autoMelee = (flags & kRuleAutoMelee) != 0;
            contract.rules.autoActivateItems = (flags & kRuleAutoActivateItems) != 0;
            contract.rules.expandedShop = (flags & kRuleExpandedShop) != 0;
            contract.rules.autoAim = (flags & kRuleAutoAim) != 0;
            contract.identity.build = string(reader, 256);
            contract.identity.runtime = string(reader, 256);
            contract.identity.content = string(reader, 64);
            contract.identity.data = string(reader, 64);
            contract.identity.language = string(reader, 32);
            if (!contract.identity.valid() || !contract.rules.valid()) {
                return std::nullopt;
            }
            result.contract = std::move(contract);
        } else {
            result.setup = reader.readString(64);
            if (!digest(result.setup)) {
                return std::nullopt;
            }
        }
        return reader.atEnd() ? std::optional{std::move(result)} : std::nullopt;
    } catch (const FormatError&) {
        return std::nullopt;
    }
}
std::vector<u8> nativeBytes(NativeKind kind, const std::string& scope,
                            const OnlineSession::NativeContract& contract, const std::string& setup,
                            u64 revision) {
    std::vector<u8> bytes;
    ByteWriter out(bytes);
    out.writeU32(kNativeMagic);
    out.writeU8(kNativeVersion);
    out.writeU8(static_cast<u8>(kind));
    out.writeU8(kNativeInputMode);
    out.writeU8(0);
    out.writeString(scope);
    if (kind == NativeKind::JoinOffer) {
        out.writeU64(revision);
    }
    if (kind == NativeKind::Offer || kind == NativeKind::JoinOffer) {
        const auto& rules = contract.rules;
        out.writeU32(rules.scene);
        const auto flags = static_cast<u8>((rules.autoMelee ? kRuleAutoMelee : 0U) |
                                           (rules.autoActivateItems ? kRuleAutoActivateItems : 0U) |
                                           (rules.expandedShop ? kRuleExpandedShop : 0U) |
                                           (rules.autoAim ? kRuleAutoAim : 0U));
        out.writeU8(flags);
        out.writeU8(rules.startupDelay);
        out.writeU8(kNativeInitialization);
        out.writeU8(0);
        string(out, contract.identity.build);
        string(out, contract.identity.runtime);
        string(out, contract.identity.content);
        string(out, contract.identity.data);
        string(out, contract.identity.language);
    } else {
        out.writeString(setup);
    }
    return bytes;
}

}
