#include <array>
#include <chrono>
#include <limits>
#include <map>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"

#include "game/rollback/MatchLockstepRoom.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using namespace gdl::test::lockstep;
}

TEST_CASE("repair admission includes retained stage segments in the wait budget",
          "[match-lockstep][match-native-agreement][journal][regroup]") {
    const bool excess = GENERATE(false, true);
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 30);
    auto& host = room->sessions[1];
    host.setRetainedTicks(excess ? 9971 : 9970);
    for (u8 peer = 1; peer <= 3; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(30, observed(peer == 2 ? 1 : 0),
                                                   MatchSession::Time{}));
    }
    pumpAgreement(*room);
    CHECK(host.dropped(2) == excess);
    CHECK(host.resyncing() == !excess);
    CHECK(host.phase() == Phase::Running);
    CHECK(room->sessions[3].phase() == Phase::Running);
    CHECK(room->sessions[3].dropped(2) == excess);
}

TEST_CASE("terminal divergence removes only the disagreeing guest in either submission order",
          "[match-lockstep][match-native-agreement][regroup]") {
    const bool lateHost = GENERATE(false, true);
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 5);
    auto& host = room->sessions[1];
    const auto epoch = host.context().epoch;
    if (!lateHost) {
        REQUIRE(host.observeNativeTerminal(epoch, 5, observed(), MatchSession::Time{}));
    }
    REQUIRE(room->sessions[2].observeNativeTerminal(epoch, 5, observed(1), MatchSession::Time{}));
    REQUIRE(room->sessions[3].observeNativeTerminal(epoch, 5, observed(), MatchSession::Time{}));
    pumpAgreement(*room);
    if (lateHost) {
        CHECK_FALSE(host.nativeTerminalAgreed(epoch, 5));
        REQUIRE(host.observeNativeTerminal(epoch, 5, observed(), MatchSession::Time{}));
        pumpAgreement(*room);
    }
    for (const u8 peer : {u8{1}, u8{3}}) {
        auto& session = room->sessions[peer];
        CHECK(session.phase() == Phase::Running);
        CHECK(session.dropped(2));
        CHECK(session.nativeTerminalAgreed(epoch, 5));
        CHECK_FALSE(session.resyncing());
    }
    CHECK(room->sessions[2].phase() == Phase::Stopped);
    CHECK(room->sessions[2].stopReason() == MatchStop::TransportFailure);
}

TEST_CASE("only the missing terminal report is quiet during a regroup",
          "[match-lockstep][match-native-agreement][regroup]") {
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 5);
    auto& host = room->sessions[1];
    const auto epoch = host.context().epoch;
    const auto guestFirst = MatchSession::Time{};
    REQUIRE(room->sessions[3].observeNativeTerminal(epoch, 5, observed(), guestFirst, true));
    pumpAgreement(*room, guestFirst);
    const auto start = guestFirst + std::chrono::seconds{2};
    REQUIRE(host.observeNativeTerminal(epoch, 5, observed(), start, true));
    CHECK(host.quietPeers(1, start).empty());
    CHECK(host.quietPeers(1, start + std::chrono::seconds{1}) == std::vector<u8>{2});
    const auto deadline = start + NativeAgreement::kRegroupTimeout;
    host.update(0, deadline - std::chrono::seconds{1});
    CHECK_FALSE(host.dropped(2));
    host.update(0, deadline);
    pumpAgreement(*room, deadline);
    CHECK(host.dropped(2));
    CHECK_FALSE(host.dropped(3));
    CHECK(host.nativeTerminalAgreed(epoch, 5));
    CHECK(room->sessions[3].nativeTerminalAgreed(epoch, 5));
    CHECK(host.quietPeers(1, deadline).empty());
}

TEST_CASE("an unshared terminal at the confirmed tick cannot stall a zero-lead group",
          "[match-lockstep][match-native-agreement][regroup]") {
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 5);
    auto& host = room->sessions[1];
    const auto epoch = host.context().epoch;
    const MatchSession::Time now{};
    REQUIRE(room->sessions[2].observeNativeTerminal(epoch, 5, observed(), now, true));
    pumpAgreement(*room);
    REQUIRE_FALSE(host.dropped(2));
    host.update(0, now);
    pumpAgreement(*room);
    for (const u8 peer : {u8{1}, u8{3}}) {
        auto& session = room->sessions[peer];
        REQUIRE(session.phase() == Phase::Running);
        REQUIRE(session.dropped(2));
        const auto drops = session.takeDrops();
        REQUIRE(drops.size() == 1);
        REQUIRE(drops.front().tick == 6);
        REQUIRE(room->inputs[peer].inputs().suspend(2, drops.front().tick));
        REQUIRE(room->inputs[peer].sample(room->commands(peer, 6, false)));
    }
    pumpAgreement(*room);
    for (const u8 peer : {u8{1}, u8{3}}) {
        REQUIRE(room->inputs[peer].advance());
        REQUIRE(room->inputs[peer].complete());
        CHECK(room->inputs[peer].confirmedTick() == 6);
    }
    CHECK(room->sessions[2].stopReason() == MatchStop::TransportFailure);
}

TEST_CASE("an early guest cannot dictate the regroup tick for the host or other guests",
          "[match-lockstep][match-native-agreement][regroup]") {
    const auto wrong = GENERATE(4U, 6U);
    const bool lateHost = GENERATE(false, true);
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 5);
    auto& host = room->sessions[1];
    const auto epoch = host.context().epoch;
    const MatchSession::Time now{};
    NativeAgreement reporter;
    const std::array links{NativeAgreement::Link{1, kHost}};
    REQUIRE(reporter.openTerminal(2, epoch, room->owners, links, wrong, now));
    REQUIRE(reporter.submit(wrong, observed(), now) == NativeAgreement::Admission::Accepted);
    REQUIRE(reporter.flush(room->wires[2], now));
    if (!lateHost) {
        REQUIRE(host.observeNativeTerminal(epoch, 5, observed(), now, true));
    }
    REQUIRE(room->sessions[3].observeNativeTerminal(epoch, 5, observed(), now, true));
    pumpAgreement(*room);
    if (lateHost) {
        REQUIRE(host.observeNativeTerminal(epoch, 5, observed(), now, true));
        pumpAgreement(*room);
    }
    CHECK(host.dropped(2));
    CHECK(host.nativeTerminalAgreed(epoch, 5));
    CHECK(room->sessions[3].nativeTerminalAgreed(epoch, 5));
    CHECK(room->sessions[2].stopReason() == MatchStop::TransportFailure);
}

TEST_CASE("a host observation mismatch orders the diverged peer to rebuild and the match goes on",
          "[match-lockstep][match-native-agreement][journal]") {
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 4});
    room->ready();
    executeThrough(*room, 30);
    REQUIRE(room->sessions[1].observeNative(30, observed(), MatchSession::Time{}));
    REQUIRE(room->sessions[2].observeNative(30, observed(1), MatchSession::Time{}));
    REQUIRE(room->sessions[3].observeNative(30, observed(), MatchSession::Time{}));
    pumpAgreement(*room);
    CHECK(room->sessions[1].phase() == Phase::Running);
    CHECK_FALSE(room->sessions[1].resyncing());
    REQUIRE(room->sessions[1].nativeAgreement());
    CHECK(room->sessions[1].nativeAgreement()->agreedTick() == 0);
    REQUIRE(room->sessions[4].observeNative(30, observed(), MatchSession::Time{}));
    pumpAgreement(*room);
    // Nobody stops: the host names peer two and restarts agreement at tick 30 everywhere.
    for (u8 peer = 1; peer <= 4; ++peer) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
        REQUIRE(room->sessions[peer].resyncing());
        CHECK(room->sessions[peer].resync()->tick == 30);
        CHECK(room->sessions[peer].resync()->peers.bits() == 0b100);
        REQUIRE(room->sessions[peer].nativeAgreement());
        CHECK(room->sessions[peer].nativeAgreement()->agreedTick() == 30);
        CHECK(room->inputs[peer].sampleReady());
    }
    const auto pending = room->sessions[1].pendingResync();
    REQUIRE(pending);
    CHECK(pending->tick == 30);
    CHECK(pending->peers.bits() == 0b100);
    CHECK(room->sessions[2].resyncRequested() == 30);
    CHECK_FALSE(room->sessions[3].resyncRequested());
    CHECK_FALSE(room->sessions[2].journalReady());
    // The host alone sends the named peer the journal of the thirty confirmed ticks.
    EpochInputJournal journal;
    REQUIRE(journal.open(room->sessions[1].context().epoch, room->owners));
    for (u64 tick = 1; tick <= 30; ++tick) {
        JournalFrame frame;
        for (u8 peer = 1; peer <= 4; ++peer) {
            for (const auto& command : room->commands(peer, tick, false)) {
                frame[command.seat] = command;
            }
        }
        REQUIRE(journal.append(tick, frame));
    }
    auto chunks = JournalPacket::chunks(journal, 1, 30, false);
    REQUIRE_FALSE(chunks.empty());
    const auto tail =
        JournalPacket::tailChunks(journal.epoch(), room->commands(1, 31, false), true);
    REQUIRE_FALSE(tail.empty());
    chunks.insert(chunks.end(), tail.begin(), tail.end());
    chunks.back().digest = room->sessions[1].recentDigest(30);
    REQUIRE(chunks.back().digest);
    CHECK_FALSE(room->sessions[2].queueJournal(2, chunks.front()));
    CHECK_FALSE(room->sessions[1].queueJournal(3, chunks.front()));
    for (const auto& chunk : chunks) {
        REQUIRE(room->sessions[1].queueJournal(2, chunk));
    }
    CHECK(room->sessions[1].queuedJournal() == chunks.size());
    REQUIRE(room->sessions[1].journalQueued(2));
    CHECK_FALSE(room->sessions[1].pendingResync());
    CHECK_FALSE(room->sessions[1].queueJournal(2, chunks.front()));
    pumpAgreement(*room);
    CHECK(room->sessions[1].queuedJournal() == 0);
    REQUIRE(room->sessions[2].journalReady());
    const auto& recorded = room->sessions[2].repairJournal();
    REQUIRE(recorded.through() == 30);
    CHECK(recorded.frame(1)->at(0).tick == 1);
    CHECK(recorded.frame(30)->at(3).tick == 30);
    CHECK(room->sessions[2].resyncDigest() == chunks.back().digest);
    const auto extra = room->sessions[2].repairTail();
    REQUIRE_FALSE(extra.empty());
    CHECK(extra.front().tick == 31);
    REQUIRE(room->sessions[2].finishResync());
    CHECK_FALSE(room->sessions[2].journalReady());
    CHECK_FALSE(room->sessions[2].resyncDigest());
    CHECK_FALSE(recorded.opened());
    CHECK(room->sessions[2].repairTail().empty());
    CHECK_FALSE(room->sessions[2].resyncing());
    CHECK_FALSE(room->sessions[2].finishResync());
    pumpAgreement(*room);
    for (u8 peer = 1; peer <= 4; ++peer) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
        CHECK_FALSE(room->sessions[peer].resyncing());
    }
    executeThrough(*room, 60);
    for (u8 peer = 1; peer <= 4; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(60, observed(), MatchSession::Time{}));
    }
    pumpAgreement(*room);
    for (u8 peer = 1; peer <= 4; ++peer) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
        REQUIRE(room->sessions[peer].nativeAgreement());
        CHECK(room->sessions[peer].nativeAgreement()->agreedTick() == 60);
    }
}

TEST_CASE("a repair outlasting the agreement deadline stops nobody",
          "[match-lockstep][match-native-agreement][journal]") {
    const bool hashedBeforeVerdict = GENERATE(false, true);
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 60);
    for (u8 peer = 1; peer <= 3; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(30, observed(peer == 2 ? 1 : 0),
                                                   MatchSession::Time{}));
    }
    if (hashedBeforeVerdict) {
        for (u8 peer = 1; peer <= 3; ++peer) {
            REQUIRE(room->sessions[peer].observeNative(60, observed(peer == 2 ? 1 : 0),
                                                       MatchSession::Time{}));
        }
    }
    pumpAgreement(*room);
    auto& guest = room->sessions[2];
    REQUIRE(guest.resyncRequested() == 30);
    if (!hashedBeforeVerdict) {
        // The others confirm sixty from input the guest sent before it heard of the repair.
        for (const u8 peer : {u8{1}, u8{3}}) {
            REQUIRE(room->sessions[peer].observeNative(60, observed(), MatchSession::Time{}));
        }
        pumpAgreement(*room);
    }
    // The rebuild takes longer than any agreement deadline; nobody is late meanwhile.
    const auto during = MatchSession::Time{} + NativeAgreement::kGuestTimeout;
    for (const u8 peer : {u8{1}, u8{3}}) {
        room->sessions[peer].update(1.0 / 60, during);
    }
    pumpAgreement(*room, during);
    for (u8 peer = 1; peer <= 3; ++peer) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
    }
    REQUIRE(guest.finishResync());
    pumpAgreement(*room, during);
    // The repair held the host's wait on the rebuilt guest: nothing is overdue once it ends.
    room->sessions[1].update(1.0 / 60, during);
    CHECK(room->sessions[1].phase() == Phase::Running);
    CHECK_FALSE(room->sessions[1].dropped(2));
    REQUIRE(guest.publishNativeInputs({}, 61));
    REQUIRE(guest.confirmNativeTick(guest.context().epoch, 60));
    CHECK(guest.observeNative(60, observed(), during));
    pumpAgreement(*room, during);
    for (u8 peer = 1; peer <= 3; ++peer) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
        REQUIRE(room->sessions[peer].nativeAgreement());
        CHECK(room->sessions[peer].nativeAgreement()->agreedTick() == 60);
    }
}

TEST_CASE("a mismatch immediately after a rebuild removes the guest and the host plays on",
          "[match-lockstep][match-native-agreement][journal][drop]") {
    auto room = std::make_unique<Room>();
    room->ready();
    executeThrough(*room, 30);
    auto& host = room->sessions[1];
    auto& guest = room->sessions[2];
    REQUIRE(host.observeNative(30, observed(), MatchSession::Time{}));
    REQUIRE(guest.observeNative(30, observed(1), MatchSession::Time{}));
    pumpAgreement(*room);
    REQUIRE(guest.resyncRequested() == 30);
    REQUIRE(guest.finishResync());
    pumpAgreement(*room);
    REQUIRE_FALSE(host.resyncing());
    executeThrough(*room, 60);
    REQUIRE(host.observeNative(60, observed(), MatchSession::Time{}));
    REQUIRE(guest.observeNative(60, observed(1), MatchSession::Time{}));
    pumpAgreement(*room);
    CHECK_FALSE(host.resyncing());
    CHECK(host.phase() == Phase::Running);
    CHECK(host.dropped(2));
    CHECK(guest.phase() == Phase::Stopped);
}

TEST_CASE("a fourth divergence in one epoch removes the guest and the host plays on",
          "[match-lockstep][match-native-agreement][journal][drop]") {
    auto room = std::make_unique<Room>();
    room->ready();
    auto& host = room->sessions[1];
    auto& guest = room->sessions[2];
    for (const u64 tick : {u64{30}, u64{90}, u64{150}}) {
        CAPTURE(tick);
        executeThrough(*room, tick);
        REQUIRE(host.observeNative(tick, observed(), MatchSession::Time{}));
        REQUIRE(guest.observeNative(tick, observed(1), MatchSession::Time{}));
        pumpAgreement(*room);
        REQUIRE(guest.resyncRequested() == tick);
        REQUIRE(guest.finishResync());
        pumpAgreement(*room);
        REQUIRE_FALSE(host.resyncing());
        executeThrough(*room, tick + 30);
        REQUIRE(host.observeNative(tick + 30, observed(), MatchSession::Time{}));
        REQUIRE(guest.observeNative(tick + 30, observed(), MatchSession::Time{}));
        pumpAgreement(*room);
        REQUIRE(host.phase() == Phase::Running);
    }
    executeThrough(*room, 210);
    REQUIRE(host.observeNative(210, observed(), MatchSession::Time{}));
    REQUIRE(guest.observeNative(210, observed(1), MatchSession::Time{}));
    pumpAgreement(*room);
    CHECK_FALSE(host.resyncing());
    CHECK(host.phase() == Phase::Running);
    CHECK(host.dropped(2));
    CHECK(guest.phase() == Phase::Stopped);
}

TEST_CASE("a rebuild that never finishes costs that guest its place, not the match",
          "[match-lockstep][journal][drop]") {
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 30);
    for (u8 peer = 1; peer <= 3; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(30, observed(peer == 2 ? 1 : 0),
                                                   MatchSession::Time{}));
    }
    pumpAgreement(*room);
    REQUIRE(room->sessions[2].resyncRequested() == 30);
    // The guest never finishes; for a while that holds nobody to account.
    const auto during = MatchSession::Time{} + std::chrono::seconds{20};
    for (const u8 peer : {u8{1}, u8{3}}) {
        room->sessions[peer].update(1.0 / 60, during);
    }
    CHECK(room->sessions[1].phase() == Phase::Running);
    CHECK_FALSE(room->sessions[1].dropped(2));
    // Past its allowance the repair costs the guest its place.
    const auto late = MatchSession::Time{} + std::chrono::seconds{31};
    room->sessions[1].update(1.0 / 60, late);
    pumpAgreement(*room, late);
    CHECK(room->sessions[1].phase() == Phase::Running);
    CHECK(room->sessions[1].dropped(2));
    CHECK_FALSE(room->sessions[1].resyncing());
    CHECK(room->sessions[3].phase() == Phase::Running);
    CHECK(room->sessions[3].dropped(2));
}

TEST_CASE("a rebuilt guest hashes again the ticks its diverged scene had already hashed",
          "[match-lockstep][match-native-agreement][journal]") {
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 60);
    for (u8 peer = 1; peer <= 3; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(30, observed(peer == 2 ? 1 : 0),
                                                   MatchSession::Time{}));
    }
    // The verdict on tick 30 comes once every peer has also hashed tick 60, the diverged
    // guest wrongly.
    for (u8 peer = 1; peer <= 3; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(60, observed(peer == 2 ? 1 : 0),
                                                   MatchSession::Time{}));
    }
    pumpAgreement(*room);
    auto& guest = room->sessions[2];
    REQUIRE(guest.resyncRequested() == 30);
    REQUIRE(guest.finishResync());
    pumpAgreement(*room);
    // Rebuilt, the guest reaches tick 60 again and hashes it as everyone else did.
    REQUIRE(guest.publishNativeInputs({}, 61));
    REQUIRE(guest.confirmNativeTick(guest.context().epoch, 60));
    CHECK(guest.observeNative(60, observed(), MatchSession::Time{}));
    pumpAgreement(*room);
    for (u8 peer = 1; peer <= 3; ++peer) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
        CHECK_FALSE(room->sessions[peer].resyncing());
        REQUIRE(room->sessions[peer].nativeAgreement());
        CHECK(room->sessions[peer].nativeAgreement()->agreedTick() == 60);
    }
}

TEST_CASE("a rebuild target dropped mid-repair leaves nothing owed and the rest carry on",
          "[match-lockstep][match-native-agreement][journal][drop]") {
    const bool transferStarted = GENERATE(false, true);
    const bool linkLost = GENERATE(false, true);
    CAPTURE(transferStarted, linkLost);
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 30);
    for (u8 peer = 1; peer <= 3; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(30, observed(peer == 2 ? 1 : 0),
                                                   MatchSession::Time{}));
    }
    pumpAgreement(*room);
    auto& host = room->sessions[1];
    REQUIRE(host.pendingResync());
    REQUIRE(host.resync()->peers.bits() == 0b100);
    EpochInputJournal journal;
    REQUIRE(journal.open(host.context().epoch, room->owners));
    for (u64 tick = 1; tick <= 30; ++tick) {
        JournalFrame frame;
        for (u8 peer = 1; peer <= 3; ++peer) {
            for (const auto& command : room->commands(peer, tick, false)) {
                frame[command.seat] = command;
            }
        }
        REQUIRE(journal.append(tick, frame));
    }
    const auto chunks = JournalPacket::chunks(journal, 1, 30, true);
    REQUIRE_FALSE(chunks.empty());
    if (transferStarted) {
        for (const auto& chunk : chunks) {
            REQUIRE(host.queueJournal(2, chunk));
        }
        REQUIRE(host.journalQueued(2));
    }
    // The target's link is lost, or the stall deadline drops it while the link stands.
    REQUIRE((linkLost ? host.disconnected(102) : host.drop(2)));
    REQUIRE(host.dropped(2));
    CHECK(host.queuedJournal() == 0);
    CHECK_FALSE(host.queueJournal(2, chunks.front()));
    pumpAgreement(*room);
    for (const u8 peer : {u8{1}, u8{3}}) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
        CHECK(room->sessions[peer].dropped(2));
        CHECK_FALSE(room->sessions[peer].resyncing());
        CHECK_FALSE(room->sessions[peer].pendingResync());
    }
}

TEST_CASE("the host ignores what a rebuilding guest reported before it was told to rebuild",
          "[match-lockstep][match-native-agreement][journal]") {
    auto room = std::make_unique<Room>();
    room->ready();
    executeThrough(*room, 60);
    // The guest's report on sixty follows its wrong one on thirty, so it reaches the host
    // only after the host has restarted agreement and ordered the rebuild.
    for (u8 peer = 1; peer <= 2; ++peer) {
        for (const u64 tick : {u64{30}, u64{60}}) {
            REQUIRE(room->sessions[peer].observeNative(tick, observed(peer == 2 ? 1 : 0),
                                                       MatchSession::Time{}));
        }
    }
    pumpAgreement(*room);
    auto& host = room->sessions[1];
    auto& guest = room->sessions[2];
    CHECK(host.phase() == Phase::Running);
    REQUIRE(host.resync());
    CHECK(host.resync()->tick == 30);
    REQUIRE(guest.resyncRequested() == 30);
    REQUIRE(guest.finishResync());
    pumpAgreement(*room);
    // Rebuilt, it confirms sixty again and hashes what the host hashed there.
    REQUIRE(room->inputs[2].complete());
    REQUIRE(guest.observeNative(60, observed(), MatchSession::Time{}));
    pumpAgreement(*room);
    for (u8 peer = 1; peer <= 2; ++peer) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
        CHECK_FALSE(room->sessions[peer].resyncing());
        REQUIRE(room->sessions[peer].nativeAgreement());
        CHECK(room->sessions[peer].nativeAgreement()->agreedTick() == 60);
    }
}

TEST_CASE("a mismatch the host's own late digest completes is repaired rather than ending play",
          "[match-lockstep][match-native-agreement][journal]") {
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 30);
    // Both guests report thirty before the host's own scene has hashed it; guest two's differs.
    REQUIRE(room->sessions[2].observeNative(30, observed(1), MatchSession::Time{}));
    REQUIRE(room->sessions[3].observeNative(30, observed(), MatchSession::Time{}));
    pumpAgreement(*room);
    auto& host = room->sessions[1];
    REQUIRE_FALSE(host.resyncing());
    REQUIRE(host.observeNative(30, observed(), MatchSession::Time{}));
    CHECK(host.phase() == Phase::Running);
    REQUIRE(host.resync());
    CHECK(host.resync()->tick == 30);
    CHECK(host.resync()->peers.bits() == 0b100);
    pumpAgreement(*room);
    for (u8 peer = 1; peer <= 3; ++peer) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
    }
    CHECK(room->sessions[2].resyncRequested() == 30);
    CHECK_FALSE(room->sessions[3].resyncRequested());
}

TEST_CASE("a drop that leaves the remaining digests disagreeing orders a repair, not an end",
          "[match-lockstep][match-native-agreement][journal][drop]") {
    // The next update orders the repair, or else the next flush before the failed stream's
    // notice could leave.
    const bool updated = GENERATE(false, true);
    CAPTURE(updated);
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 30);
    auto& host = room->sessions[1];
    REQUIRE(host.observeNative(30, observed(), MatchSession::Time{}));
    REQUIRE(room->sessions[2].observeNative(30, observed(1), MatchSession::Time{}));
    pumpAgreement(*room);
    // Guest three never reports thirty; dropping it leaves only the disagreement.
    REQUIRE_FALSE(host.resyncing());
    REQUIRE(host.drop(3));
    if (updated) {
        host.update(0.0, MatchSession::Time{});
        REQUIRE(host.resync());
    }
    pumpAgreement(*room);
    CHECK(host.phase() == Phase::Running);
    REQUIRE(host.resync());
    CHECK(host.resync()->tick == 30);
    CHECK(host.resync()->peers.bits() == 0b100);
    CHECK(room->sessions[2].phase() == Phase::Running);
    CHECK(room->sessions[2].resyncRequested() == 30);
}

TEST_CASE("after a rebuild target is dropped mid-repair the next divergence is repaired too",
          "[match-lockstep][match-native-agreement][journal][drop]") {
    const bool linkLost = GENERATE(false, true);
    CAPTURE(linkLost);
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 30);
    for (u8 peer = 1; peer <= 3; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(30, observed(peer == 2 ? 1 : 0),
                                                   MatchSession::Time{}));
    }
    pumpAgreement(*room);
    auto& host = room->sessions[1];
    REQUIRE(host.resyncing());
    REQUIRE(host.resync()->peers.bits() == 0b100);
    // The target's link goes, or the stall deadline drops it, before it reports a rebuild.
    REQUIRE((linkLost ? host.disconnected(102) : host.drop(2)));
    pumpAgreement(*room);
    for (const u8 peer : {u8{1}, u8{3}}) {
        CAPTURE(peer);
        REQUIRE_FALSE(room->sessions[peer].resyncing());
        const auto drops = room->sessions[peer].takeDrops();
        REQUIRE(drops.size() == 1);
        REQUIRE(room->inputs[peer].inputs().suspend(2, drops.front().tick));
    }
    for (u32 attempt = 0; attempt < 200 && (room->inputs[1].confirmedTick() < 60 ||
                                            room->inputs[3].confirmedTick() < 60);
         ++attempt) {
        for (const u8 peer : {u8{1}, u8{3}}) {
            if (room->inputs[peer].sampleReady()) {
                REQUIRE(room->inputs[peer].sample(
                    room->commands(peer, room->inputs[peer].sampleTick(), false)));
            }
        }
        pumpAgreement(*room);
        for (const u8 peer : {u8{1}, u8{3}}) {
            if (room->inputs[peer].advance()) {
                REQUIRE(room->inputs[peer].complete());
            }
        }
    }
    REQUIRE(room->sessions[1].observeNative(60, observed(), MatchSession::Time{}));
    REQUIRE(room->sessions[3].observeNative(60, observed(3), MatchSession::Time{}));
    pumpAgreement(*room);
    // A repair left waiting on the dropped peer would make this mismatch end the match.
    for (const u8 peer : {u8{1}, u8{3}}) {
        CAPTURE(peer);
        CHECK(room->sessions[peer].phase() == Phase::Running);
        REQUIRE(room->sessions[peer].resyncing());
        CHECK(room->sessions[peer].resync()->tick == 60);
        CHECK(room->sessions[peer].resync()->peers.bits() == 0b1000);
    }
    CHECK(room->sessions[3].resyncRequested() == 60);
}

TEST_CASE("a congested repair cannot stall another journal or take precedence over live inputs",
          "[netplay][match-lockstep][match-native-agreement][journal]") {
    auto room = std::make_unique<Room>(MatchOwners{1, 2, 3, 0});
    room->ready();
    executeThrough(*room, 30);
    for (u8 peer = 1; peer <= 3; ++peer) {
        REQUIRE(room->sessions[peer].observeNative(30, observed(peer == 1 ? 0 : 1),
                                                   MatchSession::Time{}));
    }
    pumpAgreement(*room);
    auto& host = room->sessions[1];
    REQUIRE(host.pendingResync());
    REQUIRE(host.pendingResync()->peers.bits() == 0b1100);
    EpochInputJournal journal;
    REQUIRE(journal.open(host.context().epoch, room->owners));
    for (u64 tick = 1; tick <= 30; ++tick) {
        JournalFrame frame{};
        for (u8 peer = 1; peer <= 3; ++peer) {
            for (const auto& command : room->commands(peer, tick, false)) {
                frame[command.seat] = command;
            }
        }
        REQUIRE(journal.append(tick, frame));
    }
    const auto head = JournalPacket::chunks(journal, 1, 15, false);
    auto tail = JournalPacket::chunks(journal, 16, 30, true);
    REQUIRE(head.size() == 1);
    REQUIRE(tail.size() == 1);
    tail.front().digest = host.recentDigest(30);
    for (u8 peer = 2; peer <= 3; ++peer) {
        REQUIRE(host.queueJournal(peer, head.front()));
    }
    for (u8 peer = 2; peer <= 3; ++peer) {
        REQUIRE(host.queueJournal(peer, tail.front()));
        REQUIRE(host.journalQueued(peer));
    }
    SECTION("another peer dropping cannot rotate the blocked journal") {
        struct JournalDisconnect final : Wire {
            void inspect(Connection connection, std::span<const u8> bytes,
                         Delivery /*delivery*/) override {
                if (JournalPacket::recognizes(bytes)) {
                    result = connection == 102 ? SendResult::Congested : SendResult::Disconnected;
                } else {
                    result = SendResult::Sent;
                }
            }
        } broken;
        host.flush(broken);
        REQUIRE(host.phase() == Phase::Running);
        REQUIRE(host.dropped(3));
        REQUIRE(host.queuedJournal(2) == 2);
        REQUIRE(host.queuedJournal(3) == 0);
        Wire next;
        host.flush(next);
        for (const auto& packet : next.take()) {
            if (JournalPacket::recognizes(packet.bytes)) {
                REQUIRE(packet.connection == 102);
                REQUIRE(room->sessions[2].receive(kHost, packet.bytes) == Admission::Accepted);
            }
        }
        REQUIRE(room->sessions[2].journalReady());
        return;
    }
    SECTION("the next journal can finish while the first is blocked") {}
    auto& wire = room->wires[1];
    REQUIRE(wire.sent.empty());
    wire.budgets[102] = 0;
    REQUIRE(room->inputs[1].sample(room->commands(1, 31, false)));
    host.flush(wire);
    CHECK(host.queuedJournal(2) == 2);
    CHECK(host.queuedJournal(3) == 0);
    CHECK(host.queuedJournal(4) == 0);
    CHECK(host.queuedJournal(255) == 0);
    bool gotInput = false;
    for (const auto& packet : wire.take()) {
        REQUIRE(packet.connection == 103);
        if (RollbackExchange::recognizes(packet.bytes)) {
            gotInput = true;
        }
        if (JournalPacket::recognizes(packet.bytes)) {
            REQUIRE(gotInput);
            auto& guest = room->sessions[3];
            REQUIRE(guest.receive(kHost, packet.bytes) == Admission::Accepted);
            const auto chunk = JournalPacket::decode(packet.bytes);
            REQUIRE(chunk);
            CHECK(guest.journalReady() == chunk->last);
            CHECK(guest.repairJournal().through() == (chunk->last ? 30 : 15));
        }
    }
    REQUIRE(room->sessions[3].journalReady());
    CHECK_FALSE(room->sessions[2].journalReady());
    wire.budgets.clear();
    host.flush(wire);
    CHECK(host.queuedJournal() == 0);
    for (const auto& packet : wire.take()) {
        if (JournalPacket::recognizes(packet.bytes)) {
            REQUIRE(packet.connection == 102);
            REQUIRE(room->sessions[2].receive(kHost, packet.bytes) == Admission::Accepted);
        }
    }
    REQUIRE(room->sessions[2].journalReady());
}
