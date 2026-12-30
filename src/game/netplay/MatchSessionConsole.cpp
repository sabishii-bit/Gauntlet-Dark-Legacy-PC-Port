#include <algorithm>
#include <limits>
#include <utility>

#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

#include "game/netplay/MatchSession.h"

namespace gdl::game {
namespace {
constexpr u32 kConsoleMagic = fourcc("GDLC");
constexpr u8 kConsoleVersion = 1;
constexpr usize kConsoleHeader = 37;
std::vector<u8> consolePacket(bool permission, bool enabled, u64 epoch, u64 revision, u64 request,
                              u32 grant, const ConsoleAction* action = nullptr) {
    std::vector<u8> bytes;
    ByteWriter out(bytes);
    out.writeU32(kConsoleMagic);
    out.writeU8(kConsoleVersion);
    out.writeU8(static_cast<u8>(permission ? 0 : 1));
    out.writeU8(static_cast<u8>(enabled));
    out.writeU8(action ? action->seat : u8{0});
    out.writeU64(epoch);
    out.writeU64(revision);
    out.writeU64(request);
    out.writeU32(grant);
    out.writeU8(static_cast<u8>(action ? action->line.size() : 0));
    if (action) {
        out.writeString(action->line);
    }
    return bytes;
}
}

bool MatchSession::recognizesConsole(std::span<const u8> bytes) {
    return bytes.size() >= 4 && ByteReader(bytes).readU32() == kConsoleMagic;
}

bool MatchSession::consoleReady() const {
    return m_phase == Phase::Running && m_context.transition != MatchTransition::Shop &&
           !m_resync && !m_pendingNativeContext && !m_nativeTerminal;
}
bool MatchSession::syncConsole() {
    if (m_consoleRevision == 0 || m_entering.empty()) {
        return true;
    }
    if (m_controls.size() + m_entering.count() > kControlBudget) {
        return false;
    }
    const auto bytes = consolePacket(true, m_consolePermissions, 0, m_consoleRevision, 0, 0);
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (m_entering.contains(peer) && m_links[peer] != 0) {
            m_controls.push_back({m_links[peer], bytes});
        }
    }
    return true;
}
bool MatchSession::setConsolePermissions(bool enabled) {
    if (!host() || m_phase == Phase::Offline || m_phase == Phase::Stopped ||
        m_consoleRevision == std::numeric_limits<u64>::max()) {
        return false;
    }
    if (enabled == m_consolePermissions) {
        return true;
    }
    const auto peers = std::ranges::count_if(m_links, [](auto link) { return link != 0; });
    if (m_controls.size() + static_cast<usize>(peers) > kControlBudget) {
        return false;
    }
    ++m_consoleRevision;
    m_consolePermissions = enabled;
    const auto bytes = consolePacket(true, enabled, 0, m_consoleRevision, 0, 0);
    for (const auto link : m_links) {
        if (link != 0) {
            m_controls.push_back({link, bytes});
        }
    }
    if (!enabled) {
        std::erase_if(m_consoleRequests, [](const auto& request) { return request.peer != 1; });
    }
    return true;
}
bool MatchSession::admitConsole(u8 peer, u64 epoch, u64 revision, u64 request, u32 grant,
                                const ConsoleAction& action) {
    if (!host() || !consoleReady() || !action.valid() || action.hasPlacementTail() || peer == 0 ||
        peer > 4 || dropped(peer) || epoch != m_context.epoch ||
        m_context.owners[action.seat] != peer || m_context.grants[action.seat] != grant ||
        request == 0 || request <= m_consoleSeen[peer] ||
        (peer != 1 && (!m_consolePermissions || revision != m_consoleRevision)) ||
        m_consoleRequests.size() >= kConsoleRequests) {
        return false;
    }
    m_consoleSeen[peer] = request;
    m_consoleRequests.push_back({peer, epoch, action});
    return true;
}
bool MatchSession::requestConsole(const ConsoleAction& action) {
    if (!consoleReady() || !action.valid() || action.hasPlacementTail() ||
        m_context.owners[action.seat] != m_local || (!host() && !m_consolePermissions) ||
        m_consoleNextRequest == std::numeric_limits<u64>::max()) {
        return false;
    }
    const u64 request = m_consoleNextRequest + 1;
    const u32 grant = m_context.grants[action.seat];
    if (host()) {
        if (!admitConsole(m_local, m_context.epoch, m_consoleRevision, request, grant, action)) {
            return false;
        }
    } else {
        if (m_links[1] == 0 || m_controls.size() >= kControlBudget) {
            return false;
        }
        m_controls.push_back(
            {m_links[1], consolePacket(false, false, m_context.epoch, m_consoleRevision, request,
                                       grant, &action)});
    }
    m_consoleNextRequest = request;
    return true;
}
std::optional<ConsoleAction> MatchSession::takeConsoleRequest() {
    if (!host() || !consoleReady()) {
        m_consoleRequests.clear();
        return std::nullopt;
    }
    while (!m_consoleRequests.empty()) {
        auto request = std::move(m_consoleRequests.front());
        m_consoleRequests.pop_front();
        if (request.epoch == m_context.epoch && !dropped(request.peer) &&
            (request.peer == 1 || m_consolePermissions)) {
            return std::move(request.action);
        }
    }
    return std::nullopt;
}
MatchSession::Admission MatchSession::consoleMessage(u8 peer, std::span<const u8> bytes) {
    if (bytes.size() < kConsoleHeader || bytes.size() > kConsoleHeader + ConsoleAction::kMaxLine) {
        return Admission::Invalid;
    }
    ByteReader reader(bytes);
    if (reader.readU32() != kConsoleMagic || reader.readU8() != kConsoleVersion) {
        return Admission::Invalid;
    }
    const u8 kind = reader.readU8();
    const u8 enabled = reader.readU8();
    ConsoleAction action;
    action.seat = reader.readU8();
    const u64 epoch = reader.readU64();
    const u64 revision = reader.readU64();
    const u64 request = reader.readU64();
    const u32 grant = reader.readU32();
    const usize length = reader.readU8();
    if (kind > 1 || enabled > 1 || length != reader.remaining()) {
        return Admission::Invalid;
    }
    if (kind == 0) {
        if (host() || peer != 1) {
            return Admission::WrongPeer;
        }
        if (epoch != 0 || request != 0 || grant != 0 || action.seat != 0 || length != 0 ||
            revision == 0) {
            return Admission::Invalid;
        }
        if (revision <= m_consoleRevision) {
            return revision == m_consoleRevision && (enabled != 0) != m_consolePermissions
                       ? Admission::Invalid
                       : Admission::Stale;
        }
        m_consoleRevision = revision;
        m_consolePermissions = enabled != 0;
        return Admission::Accepted;
    }
    if (!host() || peer == 1) {
        return Admission::WrongPeer;
    }
    action.line = reader.readString(length);
    if (enabled != 0 || !action.valid() || request == 0) {
        return Admission::Invalid;
    }
    if (epoch != m_context.epoch || !consoleReady() || request <= m_consoleSeen[peer] ||
        revision != m_consoleRevision || !m_consolePermissions) {
        return Admission::Stale;
    }
    if (m_context.owners[action.seat] != peer || m_context.grants[action.seat] != grant) {
        return Admission::WrongPeer;
    }
    return admitConsole(peer, epoch, revision, request, grant, action) ? Admission::Accepted
                                                                       : Admission::Stale;
}
}
