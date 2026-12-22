#include <algorithm>
#include <exception>
#include <utility>

#include "engine/core/Log.h"
#include "engine/io/ByteReader.h"

#include "game/netplay/OnlineSession.h"
#include "game/online/NativeOnlinePlayData.h"
#include "game/online/TravelOpening.h"

namespace gdl::game {
namespace {
constexpr auto kPeriod = NativeRollbackDriver::kDigestPeriod;
}

bool NativeOnlinePlay::Data::Follower::accept(Data& data, const Packet& packet) {
    auto& stage = data.level;
    if (packet.kind == Kind::Segment) {
        if (context.epoch >= packet.epoch ||
            packet.body.size() != MatchControlPacket::kBytes + 19) {
            return false;
        }
        ByteReader in(packet.body);
        const auto start = MatchControlPacket::decode(in.readBytes(MatchControlPacket::kBytes));
        if (!start || start->kind != MatchControlKind::Prepare ||
            start->context.epoch != packet.epoch) {
            return false;
        }
        const auto destination =
            NativeOnlinePlay::levelOf(*data.services.levels, start->context.scene);
        if (!destination || destination->isSecret()) {
            return false;
        }
        if (start->context.transition == MatchTransition::Start ||
            start->context.transition == MatchTransition::Travel) {
            stage = std::make_unique<Level>();
        } else {
            if (!acknowledged || destination != data.current || !stage ||
                !stage->chain.active.terminal ||
                (start->context.transition == MatchTransition::Regroup
                     ? start->context.sourceEpoch != context.epoch ||
                           start->context.sourceTick != through
                     : start->context.transition != MatchTransition::SecretReturn ||
                           start->context.sourceEpoch != context.epoch + 1)) {
                return false;
            }
            stage->shelve();
            if (!stage->chain.replayable || stage->chain.previous.size() > 4096) {
                return false;
            }
            stage->resumed.reset();
        }
        data.current = destination;
        context = start->context;
        base = stage->chain.retained;
        head = in.readU64();
        if (head > EpochInputJournal::kMaxFrames || head < base + packet.tick) {
            return false;
        }
        auto& part = stage->chain.active;
        part = {};
        part.context = context;
        part.consoleRevision = in.readU64();
        const auto permission = in.readU8();
        if (permission > 1) {
            return false;
        }
        part.consolePermissions = permission != 0;
        target = in.readU16();
        if (target > Packet::kOpeningLimit) {
            return false;
        }
        opening.clear();
        checks.clear();
        terminal = acknowledged = false;
        reported = through = 0;
        journal.clear();
        return target != 0 || begin(data);
    }
    if (!stage || context.epoch != packet.epoch || terminal) {
        return false;
    }
    if (opening.size() < target) {
        if (packet.kind != Kind::Opening || packet.tick != opening.size() || packet.body.empty() ||
            packet.body.size() > target - opening.size()) {
            return false;
        }
        opening.insert(opening.end(), packet.body.begin(), packet.body.end());
        return opening.size() < target || begin(data);
    }
    auto& part = stage->chain.active;
    if (packet.kind == Kind::Head) {
        if (!packet.body.empty() || packet.tick + base < head ||
            packet.tick + base > EpochInputJournal::kMaxFrames) {
            return false;
        }
        head = base + packet.tick;
        return true;
    }
    if (packet.kind == Kind::Drop) {
        if (packet.body.size() != 1 || packet.body[0] < 2 || packet.body[0] > 4 ||
            part.drops.size() >= 3 || packet.tick <= journal.through() ||
            !stage->driver.suspend(packet.body[0], packet.tick)) {
            return false;
        }
        part.drops.push_back({packet.body[0], context.epoch, packet.tick});
        return true;
    }
    if (packet.kind == Kind::Frames) {
        return packet.tick == journal.through() + 1 && Packet::append(journal, packet.body) &&
               journal.through() <= stage->driver.confirmedTick() + Packet::kAhead &&
               journal.through() <= through + kPeriod &&
               base + journal.through() <= EpochInputJournal::kMaxFrames;
    }
    if ((packet.kind != Kind::Digest && packet.kind != Kind::Terminal) || packet.tick <= through ||
        packet.tick != journal.through() ||
        packet.body.size() != NativeStateDigest::Digest{}.size() ||
        (packet.kind == Kind::Digest && packet.tick % kPeriod != 0)) {
        return false;
    }
    NativeRollbackDriver::ConfirmedDigest digest{packet.tick, {}};
    std::ranges::copy(packet.body, digest.digest.begin());
    checks.push_back(digest);
    through = packet.tick;
    head = std::max(head, base + through);
    terminal = packet.kind == Kind::Terminal;
    return true;
}

bool NativeOnlinePlay::Data::Follower::begin(Data& data) {
    auto& stage = *data.level;
    if (!journal.open(context.epoch, context.owners)) {
        return false;
    }
    if (context.transition == MatchTransition::Regroup) {
        ByteReader in(opening);
        auto& arrivals = stage.chain.active.arrivals;
        SeatSet seen;
        while (!in.atEnd()) {
            const auto seat = in.readU8();
            if (seat >= context.owners.size() || context.owners[seat] < 2 || seen.contains(seat)) {
                return false;
            }
            const auto profile = CharacterProfilePacket::decode(in.readBytes(in.readU16()));
            if (!profile || !profile->valid()) {
                return false;
            }
            seen.insert(seat);
            arrivals.push_back({seat, profile->gameplayCopy()});
        }
        const auto& previous = stage.chain.previous.back();
        if (!stage.driver.tentativeTerminal() ||
            stage.driver.tentativeTerminal()->outcome != PlayOutcome::Regroup) {
            return false;
        }
        for (usize seat = 0; seat < context.owners.size(); ++seat) {
            if (seen.contains(seat) != (context.owners[seat] != 0 &&
                                        context.owners[seat] != previous.context.owners[seat])) {
                return false;
            }
        }
        if (!stage.changeParty(context, arrivals)) {
            return false;
        }
    } else {
        auto record = TravelOpening::replay(opening, context, *data.current);
        if (!record) {
            return false;
        }
        if (context.transition == MatchTransition::SecretReturn) {
            if (!stage.driver.tentativeTerminal() ||
                stage.driver.tentativeTerminal()->outcome != PlayOutcome::Travel) {
                return false;
            }
            stage.unbind();
            stage.scene.suspendForChallenge();
            stage.resumed = SecretReturnCommand{record->members, record->options.consoleCheats,
                                                record->stopTimeTotal, record->options.position,
                                                context.challengeWon};
            stage.resumed->execute(stage.scene, data.setup->stopTimeTotal());
        } else {
            const auto profiles =
                Data::profilesOf(record->members, context.owners).value_or(MatchParty{});
            const auto& contract = *data.session->nativeContract();
            const auto& rules = contract.rules;
            const auto& identity = contract.identity;
            data.setup = NativePlaySetup::create(
                data.shown, data.session->room()->settings, profiles, record->options,
                {context.scene, rules.autoMelee, rules.autoActivateItems, rules.expandedShop,
                 rules.autoAim, identity.build, identity.content, identity.data,
                 data.services.mechanics});
            if (!data.setup) {
                return false;
            }
            data.shown = data.setup->config();
            data.services.config = &data.shown;
            data.stages.bind(*data.device, data.services,
                             {.haptics = &data.seatRumble,
                              .stopTimeTotal = &data.setup->stopTimeTotal(),
                              .hudStyles = data.followLinks.hudStyles,
                              .soundtracks = data.followLinks.soundtracks});
            data.stages.installExpansions(data.session->room()->settings.expansions);
            stage.opening = std::move(*record);
            if (!data.stages.build(stage.opening, {}, stage.world, stage.scene) ||
                !stage.scene.nativePresentationReady()) {
                return false;
            }
        }
        if (!stage.scene.beginRecordedAudio(context.epoch)) {
            return false;
        }
    }
    return stage.driver.bindFollower(stage.scene, context);
}

bool NativeOnlinePlay::Data::Follower::advance(Data& data) {
    if (context.epoch == 0 || !journal.opened() || acknowledged || through == 0) {
        return true;
    }
    auto& stage = *data.level;
    auto& part = stage.chain.active;
    auto& driver = stage.driver;
    if (driver.confirmedTick() < through) {
        const auto result =
            driver.follow(journal, through, 120, checks, std::chrono::milliseconds{12});
        if (result.status == NativeRollbackDriver::Status::Failed) {
            log::error("Native follower diverged at epoch {} tick {} (failure {})", context.epoch,
                       driver.nextTick(), static_cast<u32>(driver.failure()));
            return false;
        }
        for (const auto& check : result.digests) {
            part.periods.push_back(check.digest);
        }
        if (result.terminalDigest) {
            if (!terminal || result.terminalDigest->tick != through) {
                return false;
            }
            part.terminal = result.terminalDigest;
        }
        std::erase_if(checks,
                      [&](const auto& value) { return value.tick <= driver.confirmedTick(); });
    }
    const auto tick = driver.confirmedTick();
    const auto fraction = static_cast<f32>(base + tick) / static_cast<f32>(head);
    if (terminal && tick == through) {
        if (!part.terminal) {
            return false;
        }
        const auto& digest = part.terminal->digest;
        acknowledged = data.session->reportProgress(
            fraction,
            Packet{Kind::Verdict, context.epoch, tick, {digest.begin(), digest.end()}}.encode());
    } else if (tick >= reported + 15) {
        if (data.session->reportProgress(
                fraction, Packet{Kind::Progress, context.epoch, tick, {}}.encode())) {
            reported = tick;
        }
    }
    return true;
}

bool NativeOnlinePlay::follow(RenderDevice& device, const GameServices& services,
                              OnlineSession& session, const GameConfig& config,
                              const Links& links) {
    auto& data = *m_data;
    if (data.phase != Phase::Closed || session.host() ||
        session.phase() != OnlineSession::Phase::Waiting || !session.nativeContract() ||
        !services.levels || !session.room()) {
        return false;
    }
    if (!data.follower) {
        data.device = &device;
        data.services = services;
        data.session = &session;
        data.shown = config;
        data.followLinks = links;
        data.follower.emplace(Data::Follower{});
    }
    auto& follower = *data.follower;
    try {
        for (const auto& event : session.takeFeed()) {
            const auto packet = Data::Packet::decode(event.bytes);
            if (!packet || !follower.accept(data, *packet)) {
                log::error("Native follower refused packet at epoch {} through {}",
                           follower.context.epoch, follower.through);
                return false;
            }
        }
        return follower.advance(data);
    } catch (const std::exception& error) {
        log::error("Native follower failed: {}", error.what());
        return false;
    }
}
}
