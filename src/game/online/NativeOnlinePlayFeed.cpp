#include <algorithm>
#include <utility>

#include "engine/core/Log.h"
#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

#include "game/netplay/OnlineSession.h"
#include "game/online/NativeOnlinePlayData.h"
#include "game/online/TravelOpening.h"

namespace gdl::game {
namespace {
constexpr auto kPeriod = NativeRollbackDriver::kDigestPeriod;
constexpr auto kVerdict = std::chrono::seconds{2};
constexpr auto kGrouping = std::chrono::seconds{2};
constexpr auto kRetry = std::chrono::seconds{5};
constexpr u64 kNear = 90;
constexpr usize kBurst = 8192;
constexpr usize kRate = usize{128} * 1024;
}

bool NativeOnlinePlay::Data::Feed::fill(const Level& source, const MatchSession& match) {
    const auto& chain = source.chain;
    if (segment > chain.previous.size()) {
        return false;
    }
    const bool live = segment == chain.previous.size();
    const auto& part = live ? chain.active : chain.previous[segment];
    const auto& journal = live ? source.driver.journal() : part.journal;
    const auto& context = part.context;
    const auto head = journal.through();
    if (epoch != context.epoch) {
        dropped = {};
        sent = acknowledged = 0;
        terminal = verified = false;
        auto begin =
            MatchControlPacket::encode({MatchControlKind::Prepare, MatchStop::None, context});
        if (!begin) {
            return false;
        }
        auto& body = *begin;
        ByteWriter out(body);
        out.writeU64(chain.retained + source.driver.journal().through());
        out.writeU64(part.consoleRevision);
        out.writeU8(part.consolePermissions ? 1 : 0);
        std::optional<Packet::Bytes> opening;
        if (segment == 0) {
            opening = TravelOpening::record(context, source.opening);
        } else if (context.transition == MatchTransition::Regroup) {
            std::vector<u8> delta;
            ByteWriter writer(delta);
            for (const auto& member : part.arrivals) {
                const auto profile = CharacterProfile::capture(member.save);
                if (!profile) {
                    return false;
                }
                const auto bytes = CharacterProfilePacket::encode(*profile);
                if (!bytes) {
                    return false;
                }
                writer.writeU8(static_cast<u8>(member.player));
                writer.writeU16(static_cast<u16>(bytes->size()));
                writer.writeBytes(*bytes);
            }
            opening = std::move(delta);
        } else {
            const auto& delta = live ? source.resumed : part.delta;
            if (!delta) {
                return false;
            }
            StageOpeningBuilder::Opening resume{
                source.opening.stage, delta->members, {}, delta->stopTimeTotal};
            resume.options.consoleCheats = delta->cheats;
            resume.options.position = delta->relocation;
            opening = TravelOpening::record(context, resume);
        }
        if (!opening || opening->size() > Packet::kOpeningLimit) {
            return false;
        }
        epoch = context.epoch;
        out.writeU16(static_cast<u16>(opening->size()));
        queued.push_back(Packet{Kind::Segment, epoch, head, std::move(body)}.encode());
        for (usize offset = 0; offset < opening->size(); offset += Packet::kFragment) {
            const auto bytes = std::span{*opening}.subspan(
                offset, std::min(Packet::kFragment, opening->size() - offset));
            queued.push_back(
                Packet{Kind::Opening, epoch, offset, {bytes.begin(), bytes.end()}}.encode());
        }
        reportedHead = head;
        return true;
    }
    if (verified && !live) {
        ++segment;
        return fill(source, match);
    }
    if (terminal) {
        return true;
    }
    if (live && head >= reportedHead + kPeriod) {
        queued.push_back(Packet{Kind::Head, epoch, head, {}}.encode());
        reportedHead = head;
    }
    const auto drops = live ? match.dropsFor(epoch) : part.drops;
    for (const auto& drop : drops) {
        if (!dropped.contains(drop.peer) && drop.tick <= head) {
            queued.push_back(Packet{Kind::Drop, epoch, drop.tick, {drop.peer}}.encode());
            dropped.insert(drop.peer);
        }
    }
    const u64 limit = std::min(head, acknowledged + Packet::kAhead);
    const bool ends = part.terminal && head == part.terminal->tick;
    if (sent < limit) {
        const auto through = std::min((sent / kPeriod + 1) * kPeriod, limit);
        if (through % kPeriod != 0 && (!ends || through != head)) {
            return true;
        }
        if (!Packet::frames(queued, journal, sent + 1, through)) {
            return false;
        }
        sent = through;
        terminal = ends && sent == head;
        const auto& digest = terminal ? part.terminal->digest
                                      : part.periods.at(static_cast<usize>(sent / kPeriod - 1));
        queued.push_back(Packet{
            terminal ? Kind::Terminal : Kind::Digest, epoch, sent, {digest.begin(), digest.end()}}
                             .encode());
    }
    return true;
}

bool NativeOnlinePlay::Data::Feed::receive(const Packet& packet, const Level& source) {
    if (packet.epoch != epoch || packet.tick < acknowledged || packet.tick > sent) {
        return false;
    }
    if (packet.kind == Kind::Progress && packet.body.empty()) {
        acknowledged = packet.tick;
        return true;
    }
    if (packet.kind != Kind::Verdict || !terminal || packet.tick != sent) {
        return false;
    }
    const auto& chain = source.chain;
    const auto& part = segment < chain.previous.size() ? chain.previous[segment] : chain.active;
    if (!part.terminal || !std::ranges::equal(packet.body, part.terminal->digest)) {
        return false;
    }
    verified = true;
    acknowledged = sent;
    return true;
}

bool NativeOnlinePlay::Data::serveFollowers() {
    if (!session->host()) {
        return true;
    }
    const auto waiting = session->followers();
    std::erase_if(feeds, [&](const auto& entry) {
        return std::ranges::find(waiting, entry.first, &OnlineSession::Follower::connection) ==
               waiting.end();
    });
    if (!level || !level->chain.replayable || level->world.ref().isSecret() ||
        !level->chain.active.context.valid() || level->driver.journal().epoch() != epoch ||
        level->chain.retained + level->driver.journal().through() > EpochInputJournal::kMaxFrames) {
        return true;
    }
    const auto packets = session->takeFeed();
    const auto firstEpoch =
        level->chain.previous.empty() ? epoch : level->chain.previous.front().context.epoch;
    const auto now = Clock::now();
    for (const auto& peer : waiting) {
        auto& feed = feeds[peer.connection];
        if (feed.epoch != 0 && feed.epoch < firstEpoch) {
            feed = {};
        }
        feed.selected = peer.selected;
        for (const auto& event : packets) {
            if (event.connection == peer.connection) {
                if (const auto packet = Packet::decode(event.bytes)) {
                    feed.receive(*packet, *level);
                }
            }
        }
        if (feed.updated == Clock::time_point{}) {
            feed.budget = kBurst;
        }
        feed.budget = std::min<f64>(
            kBurst, feed.budget + kRate * std::chrono::duration<f64>(now - feed.updated).count());
        feed.updated = now;
        for (usize n = 0; n < 8; ++n) {
            if (feed.queued.empty() &&
                (!feed.fill(*level, session->match()) || feed.queued.empty())) {
                break;
            }
            const auto size = static_cast<f64>(feed.queued.front().size() + 4);
            if (size > feed.budget || !session->sendFeed(peer.connection, feed.queued.front())) {
                break;
            }
            feed.budget -= size;
            feed.queued.pop_front();
        }
    }
    return true;
}

bool NativeOnlinePlay::Data::pressRegroup() {
    if (requested || !session->host() || feeds.empty() || !level->driver.sampleReady() ||
        !level->scene.canRegroup(
            MatchContext::seatsOf(session->match().context().owners, 1).bits())) {
        return false;
    }
    const auto now = Clock::now();
    for (auto& [link, feed] : feeds) {
        if (!feed.selected || feed.misses >= 2 || feed.epoch != epoch || feed.acknowledged == 0 ||
            feed.acknowledged + kNear < level->driver.confirmedTick()) {
            feed.eligible = {};
            continue;
        }
        if (feed.eligible == Clock::time_point{}) {
            const auto profiles = session->joiningProfiles(link);
            if (!profiles) {
                continue;
            }
            std::vector<PartyMember> arrivals;
            for (usize seat = 0; seat < profiles->size(); ++seat) {
                if (const auto& profile = profiles->at(seat)) {
                    arrivals.push_back({static_cast<s32>(seat), profile->gameplayCopy()});
                }
            }
            if (arrivals.empty() || !level->scene.preloadArrivals(arrivals)) {
                continue;
            }
            feed.eligible = now;
        }
        if (now - feed.eligible >= (feed.misses != 0 ? kRetry : kGrouping)) {
            requested = true;
        }
    }
    if (requested) {
        for (auto& [link, feed] : feeds) {
            feed.invited = feed.eligible != Clock::time_point{};
        }
    }
    return requested;
}

bool NativeOnlinePlay::Data::regroup() {
    if (!level || !terminal || boundary || !level->chain.active.terminal) {
        return false;
    }
    auto& match = session->match();
    Boundary next;
    next.transition = MatchTransition::Regroup;
    next.sourceOwners = match.context().owners;
    next.sourceEpoch = epoch;
    next.sourceTick = terminal->tick;
    next.scene = match.context().scene;
    if (session->host()) {
        const auto now = Clock::now();
        if (verdictDeadline == Clock::time_point{}) {
            verdictDeadline = now + kVerdict;
        }
        for (auto& [link, feed] : feeds) {
            if (feed.invited && !feed.verified && now < verdictDeadline) {
                return true;
            }
        }
        for (auto& [link, feed] : feeds) {
            if (feed.invited && feed.verified && feed.epoch == epoch) {
                next.verified.push_back(link);
            } else if (feed.invited) {
                ++feed.misses;
            }
            feed.invited = false;
            feed.eligible = {};
        }
    }
    level->chain.active.drops = match.dropsFor(epoch);
    for (usize seat = 0; seat < consoleCheats.size(); ++seat) {
        consoleCheats[seat] = level->scene.cheats(static_cast<s32>(seat));
    }
    next.members = level->scene.party();
    if (const auto* pending = match.pendingNativeContext(); pending && !next.matches(*pending)) {
        return false;
    }
    boundary = std::move(next);
    terminal.reset();
    if (!match.completeNativeBoundary(epoch, boundary->sourceTick)) {
        return false;
    }
    return !session->host() || prepareBoundary();
}

bool NativeOnlinePlay::Data::Level::changeParty(const MatchContext& context,
                                                std::span<const PartyMember> arrivals) {
    detach();
    for (const auto& player : scene.participants()) {
        const auto seat = player.actor.player();
        if (!player.departed &&
            (context.owners[static_cast<usize>(seat)] == 0 ||
             std::ranges::find(arrivals, seat, &PartyMember::player) != arrivals.end())) {
            scene.cull(seat);
        }
    }
    if (!arrivals.empty() &&
        !scene.admit(arrivals, MatchContext::seatsOf(context.owners, 1).bits())) {
        return false;
    }
    return scene.continueRecordedAudio(context.epoch);
}

bool NativeOnlinePlay::Data::enterRegroup(const MatchParty& profiles) {
    auto& match = session->match();
    const auto& next = match.context();
    const bool newcomer = epoch == 0;
    if (!level || !current || !level->chain.active.terminal ||
        level->chain.active.context.epoch != next.sourceEpoch ||
        level->chain.active.terminal->tick != next.sourceTick ||
        (!newcomer && (!boundary || !boundary->matches(next)))) {
        return false;
    }
    const auto& before = level->chain.active.context.owners;
    MatchOwners continuing{};
    MatchParty previous;
    std::vector<PartyMember> arrivals;
    auto members = level->scene.party();
    for (usize seat = 0; seat < before.size(); ++seat) {
        if (next.owners[seat] == 0) {
            consoleCheats[seat] = {};
        } else if (next.owners[seat] != before[seat]) {
            if (!profiles[seat]) {
                return false;
            }
            arrivals.push_back({static_cast<s32>(seat), profiles[seat]->gameplayCopy()});
            consoleCheats[seat] = {};
        } else {
            continuing[seat] = before[seat];
            previous[seat] = profiles[seat];
            consoleCheats[seat] = level->scene.cheats(static_cast<s32>(seat));
        }
    }
    std::erase_if(members, [&](const PartyMember& member) {
        return continuing[static_cast<usize>(member.player)] == 0;
    });
    const auto local = profilesOf(members, continuing);
    if (!local || !sameProfiles(*local, previous)) {
        return false;
    }
    NativeRollbackDriver::CarryOver carry;
    if (!newcomer) {
        keepShopTrades(next.sourceTick);
        towerShop.visits().regroup(epoch, next.epoch);
        carry = level->driver.regroupCarry();
    }
    level->shelve();
    level->resumed.reset();
    if (!level->changeParty(next, arrivals)) {
        return false;
    }
    if (newcomer) {
        const auto seating = StageOpeningBuilder::Seating::of(session->seats());
        level->scene.setLocalSeats(seating.localSeats);
        level->scene.setViewSeat(seating.viewSeat);
        level->scene.holdMusic(false);
        if (!towerShop.openFor(*device, services, level->scene, session->seats())) {
            return false;
        }
    }
    auto& part = level->chain.active;
    part = {};
    part.context = next;
    part.arrivals = std::move(arrivals);
    part.consoleRevision = match.consoleRevision();
    part.consolePermissions = match.consolePermissions();
    if (!level->driver.bind(level->scene, next, match.localPeer(),
                            NativeRollbackDriver::AudioMode::Required) ||
        (!newcomer && !level->driver.resumeRegroup(std::move(carry))) || !level->attach(match) ||
        !applyDrops(*level)) {
        return false;
    }
    epoch = next.epoch;
    requested = false;
    verdictDeadline = {};
    outcome = NativeRollbackDriver::Status::Held;
    boundary.reset();
    terminal.reset();
    phase = Phase::Playing;
    log::info("Native online regroup: {} (epoch {}, peer {})", current->name, epoch,
              match.localPeer());
    return match.loaded();
}
}
