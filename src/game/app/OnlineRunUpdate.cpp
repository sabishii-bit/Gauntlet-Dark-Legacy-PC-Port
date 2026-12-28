#include <algorithm>
#include <chrono>
#include <exception>
#include <format>
#include <future>
#include <utility>

#include "engine/core/Log.h"
#include "engine/io/File.h"

#include "game/app/OnlineRun.h"
#if GDL_ENABLE_NETPLAY
#include "game/app/NativeOnlineIdentity.h"
#endif
#include "engine/core/Types.h"

#include "game/app/OnlineRunImpl.h"
namespace gdl::game {
void OnlineRun::update(const SessionInputs::Frame& devices, const MenuInput& menu, bool read) {
    if (!m_impl) {
        return;
    }
#if GDL_ENABLE_NETPLAY
    auto& run = *m_impl;
    auto& session = *run.session;
    const auto words = [&](std::string_view key) {
        return std::string(run.services.strings->get(key));
    };
    if (run.transport->phase() == SessionTransport::Phase::Opening) {
        return;
    }
    if (run.transport->phase() == SessionTransport::Phase::Failed) {
        status(*run.device, "Connection failed: " + run.transport->error());
        session.leave();
        run.finish();
        return;
    }
    if (!run.finished && session.host() && !run.invitationWritten &&
        !run.invitationOutput.empty()) {
        try {
            replaceTextFile(run.invitationOutput, run.transport->invitation());

            log::info("Online invitation ready");
            run.invitationWritten = true;
        } catch (const std::exception&) {
            status(*run.device, "Connection failed: unable to save the invitation file.");
            session.leave();
            run.finish();
            return;
        }
    }
    if (run.finished) {
        session.update(1.0 / 60);
        return;
    }
    const bool closed = run.nativePlay.phase() == NativeOnlinePlay::Phase::Closed;
    if (closed) {
        if (!run.nativeConfigured) {
            if (!run.identityResult.valid() ||
                run.identityResult.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                status(*run.device, words("netplay.checkingCompatibility"));
                return;
            }
            const auto identity = run.identityResult.get();
            std::optional<OnlineSession::NativeRules> rules;
            if (session.host()) {
                rules = OnlineSession::NativeRules{};
                const auto scene = NativeOnlinePlay::sceneId(*run.services.levels, run.initial);
                if (!scene) {
                    status(*run.device, "Online initial stage is not in the native catalog.");
                    session.leave();
                    run.finish();
                    return;
                }
                rules->scene = *scene;
                rules->autoMelee = run.config.combat.autoMelee;
                rules->autoActivateItems = run.config.combat.autoActivateItems;
                rules->expandedShop = run.config.game.expandedShop;
                rules->autoAim = run.config.combat.autoAim;
            }
            if (!identity || !run.identityInputs ||
                !NativeOnlineIdentity::numericMatches(*run.identityInputs) ||
                !session.configureNative(
                    {run.build, identity->runtime, run.content, identity->data, identity->language},
                    rules)) {
                status(*run.device, words("netplay.compatibilityFailed"));
                session.leave();
                run.finish();
                return;
            }
            run.nativeConfigured = true;
        }
        session.update(1.0 / 60);
        if (session.phase() == OnlineSession::Phase::Waiting && session.nativeContract() &&
            !run.nativePlay.follow(*run.device, run.services, session, run.config, run.links)) {
            log::error("Native online catch-up failed");
            status(*run.device, words("netplay.sceneSetupFailed"));
            session.leave();
            run.finish();
            return;
        }
        if (session.nativeSetupPending()) {
            const auto* contract = session.nativeContract();
            const auto* profiles = session.party();
            if (contract != nullptr && profiles != nullptr && session.room() != nullptr) {
                const auto& rules = contract->rules;
                const auto& identity = contract->identity;

                run.config.text.language = identity.language;
                run.nativeSetup = NativePlaySetup::create(
                    run.config, session.room()->settings, *profiles, run.options,
                    {rules.scene, rules.autoMelee, rules.autoActivateItems, rules.expandedShop,
                     rules.autoAim, identity.build, identity.content, identity.data,
                     run.services.mechanics});
            }
            if (!run.nativeSetup || !session.confirmNativeSetup(run.nativeSetup->digest())) {
                status(*run.device, words("netplay.partyMismatch"));
                session.leave();
                run.finish();
                return;
            }
        }
        if (session.phase() == OnlineSession::Phase::Lobby) {
            const auto* room = session.room();
            if (room != nullptr) {

                if (!run.interactive || run.startRequested) {
                    session.ready();
                }
                if (run.interactive) {
                    if (run.startRequested) {
                        session.start();
                    }
                    status(*run.device, run.startRequested ? words("netplay.loadingStage")
                                        : !session.host() && run.selected
                                            ? words("netplay.waitingToJoin")
                                            : std::string{});
                } else {
                    status(*run.device, std::format("Test room {} - {} machine(s). {}", room->code,
                                                    room->members.size(),
                                                    session.host() ? "Press Start to begin."
                                                                   : "Waiting for host."));
                }
                if (!run.interactive && session.host() &&
                    (run.dropIn ||
                     (room->members.size() > 1 && (run.autoStart || menu.start || menu.select)))) {
                    if (run.dropIn) {
                        session.adoptStartupDelay(0);
                    } else {
                        run.chooseStartupDelay();
                    }
                    session.start();
                }
            }
        } else if (session.phase() == OnlineSession::Phase::Waiting) {
            status(*run.device, run.selected ? words("netplay.waitingToJoin") : std::string{});
        } else if (session.phase() == OnlineSession::Phase::Active) {
            const auto rules = session.room()->settings;
            run.config.difficulty.level = DifficultyConfig::kNames[rules.difficulty];
            run.config.multiplayer.mode = static_cast<MultiplayerMode>(rules.friendlyFire);
            run.config.multiplayer.soloCamera = rules.camera == 1;
            applyRoomRules(run.services.mechanics, rules.mechanics, run.config.game);
            const bool opened =
                run.identityInputs && NativeOnlineIdentity::numericMatches(*run.identityInputs) &&
                run.nativePlay.open(*run.device, run.services, session, run.selection,
                                    std::move(run.nativeSetup), run.links);
            if (!opened) {
                status(*run.device, words("netplay.sceneSetupFailed"));
                session.leave();
                run.finish();
            } else {

                run.nativePlay.followSettings(run.config);
                if (const auto* profiles = session.party()) {
                    run.notices.observe(session.match().activeOwners(), *profiles,
                                        *run.services.strings);
                }
                status(*run.device, words("netplay.loadingStage"));
            }
        }
    } else {

        const auto now = std::chrono::steady_clock::now();
        const auto phase = run.nativePlay.update(devices, read);
        const auto completed = run.nativePlay.simulatedTick();
        const auto& context = session.match().context();
        const auto epoch = context.epoch;
        const auto* party = MatchContext::admitsMembers(context.transition)
                                ? session.match().travelParty()
                                : session.party();
        if ((phase == NativeOnlinePlay::Phase::Playing ||
             phase == NativeOnlinePlay::Phase::Paused) &&
            session.match().phase() == MatchSession::Phase::Running && completed > 0 &&
            (epoch != run.reportedEpoch || completed / 300 > run.reportedTick / 300)) {
            run.reportedEpoch = epoch;
            run.reportedTick = completed;
            log::info("Native online progress: epoch {} tick {} ({})", epoch, completed,
                      session.host() ? "host" : "guest");
            const auto stats = run.nativePlay.rollbackStatistics();
            log::info("Native rollback: {} native ticks, {} replayed, {} corrections (longest "
                      "replay {}), {} stalls, {} pacing idles, confirmed tick {}",
                      stats.nativeTicks, stats.replayTicks, stats.corrections, stats.maxReplay,
                      stats.stalls, stats.pacingIdles, run.nativePlay.confirmedTick());
        }
        if (phase == NativeOnlinePlay::Phase::Playing || phase == NativeOnlinePlay::Phase::Paused) {

            PeerSet quiet;
            PeerSet dropped;
            for (const u8 peer : session.match().quietPeers(MatchSession::kQuietAfter, now)) {
                quiet.insert(peer);
            }
            for (u8 peer = 1; peer <= 4; ++peer) {
                if (session.match().dropped(peer)) {
                    dropped.insert(peer);
                }
            }
            if (!run.linksDue || now >= *run.linksDue || quiet != run.linksQuiet ||
                dropped != run.linksDropped) {
                run.linksDue =
                    now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<f64>(kLinkRefreshSeconds));
                run.linksQuiet = quiet;
                run.linksDropped = dropped;
                std::vector<LinkPeer> peers;
                for (const auto& member : session.memberLinks()) {
                    peers.push_back(
                        {member.peer, member.seats,
                         member.link ? std::optional{member.link->pingMs} : std::nullopt,
                         session.match().originAge(member.peer), quiet.contains(member.peer),
                         dropped.contains(member.peer)});
                }
                m_links.update(*run.device, party != nullptr ? linkRows(peers, *party)
                                                             : std::vector<PeerLinkPanel::Row>{});
            }
        } else {
            run.linksDue.reset();
            m_links.clear();
        }

        std::optional<std::string> stall;
        const bool resyncing = session.match().resyncing();
        if ((phase == NativeOnlinePlay::Phase::Playing ||
             phase == NativeOnlinePlay::Phase::Paused) &&
            !resyncing) {
            const auto quiet = session.match().quietPeers(kStallNoticeSeconds, now);
            const f64 seconds = session.match().quietSeconds(now);
            if (!quiet.empty() && seconds >= kStallDeadlineSeconds) {
                bool dropped = false;
                if (session.host()) {
                    for (const u8 peer : session.match().quietPeers(kStallDeadlineSeconds, now)) {
                        dropped = session.match().drop(peer) || dropped;
                    }
                }
                const bool hostQuiet = std::ranges::find(quiet, u8{1}) != quiet.end();
                if (!dropped && (session.host() || hostQuiet)) {
                    status(*run.device, words("netplay.playerTimeout"));
                    session.leave();
                    run.finish();
                    return;
                }
            }
            if (!session.match().quietPeers(kStallNoticeSeconds, now).empty()) {
                stall = stallNotice(seconds, run.services.strings->get("netplay.stall"));
            }
        }

        if (party) {
            run.notices.observe(session.match().activeOwners(), *party, *run.services.strings);
        }
        const bool visible = !stall && !resyncing && !run.nativePlay.entryVisible() &&
                             (phase == NativeOnlinePlay::Phase::Playing ||
                              phase == NativeOnlinePlay::Phase::Paused ||
                              phase == NativeOnlinePlay::Phase::Shopping);
        const auto* notice = run.notices.advance(now, visible);
        if (stall) {
            status(*run.device, *stall);
            return;
        }
        if (resyncing && phase == NativeOnlinePlay::Phase::Playing) {
            status(*run.device, words("netplay.playerResync"));
            return;
        }
        switch (phase) {
        case NativeOnlinePlay::Phase::Loading:
            status(*run.device, words("netplay.loadingStage"));
            break;
        case NativeOnlinePlay::Phase::Playing:
        case NativeOnlinePlay::Phase::Shopping:
        case NativeOnlinePlay::Phase::Paused:
            status(*run.device, notice ? *notice : run.menuLine);
            break;
        case NativeOnlinePlay::Phase::Resyncing:
            status(*run.device, words("netplay.hostResync"));
            break;
        case NativeOnlinePlay::Phase::Finished:

            status(*run.device, run.nativePlay.outcome() == NativeRollbackDriver::Status::Leave
                                    ? words("netplay.playerLeft")
                                    : words("netplay.finished"));
            break;
        case NativeOnlinePlay::Phase::Failed: {
            const auto detail = run.nativePlay.failureDetail();
            status(*run.device,
                   std::format("{}{} Escape exits.", detail, detail.ends_with('.') ? "" : "."));
            run.finish();
            break;
        }
        default: break;
        }
    }
    if (!run.finished && session.phase() == OnlineSession::Phase::Failed) {
        if (session.failure() == OnlineSession::Failure::Compatibility) {
            status(*run.device, words("netplay.compatibilityFailed"));
            return;
        }
        using Failure = HostedRoom::Failure;
        switch (run.service->failure()) {
        case Failure::Connection: status(*run.device, words("netplay.connectionLost")); return;
        case Failure::Version: status(*run.device, words("netplay.versionMismatch")); return;
        case Failure::Assets: status(*run.device, words("netplay.assetMismatch")); return;
        case Failure::Expansions: {
            RoomSettings missing;
            missing.expansions = run.service->missingExpansions();
            std::string names;
            for (const auto& world : run.expansions) {
                if (missing.hasExpansion(world.id)) {
                    if (!names.empty()) {
                        names += ", ";
                    }
                    names += words(world.label);
                }
            }
            if (!names.empty()) {
                names += ": ";
            }
            status(*run.device, names + words("netplay.assetMismatch"));
            return;
        }
        case Failure::Full: status(*run.device, words("netplay.full")); return;
        case Failure::Protocol: status(*run.device, words("netplay.protocolMismatch")); return;
        case Failure::Started:
        case Failure::None: break;
        }
        if (session.failure() == OnlineSession::Failure::Timeout) {
            status(*run.device, words("netplay.joinTimeout"));
            return;
        }
        status(*run.device, session.failureDetail().empty()
                                ? std::format("Connection failed ({}). Escape exits.",
                                              static_cast<u32>(session.failure()))
                                : std::format("{}{} Escape exits.", session.failureDetail(),
                                              session.failureDetail().ends_with('.') ? "" : "."));
    }
#else
    (void)devices;
    (void)menu;
    (void)read;
#endif
}
}
