#include "game/online/NativeRollbackDriver.h"

#include <algorithm>
#include <array>
#include <deque>
#include <exception>
#include <functional>
#include <iterator>
#include <map>
#include <utility>
#include <vector>

#include "engine/io/NativeStateDigest.h"

#include "game/characters/CharacterProfile.h"
#include "game/rollback/LocalStateHistory.h"
#include "game/scenes/play/PlayDialogueMediator.h"

namespace gdl::game {

struct NativeRollbackDriver::Load {
    // Identity only: a released scene is never dereferenced through this record.
    const PlayScene* scene = nullptr;
    u64 generation = 0;
    bool failed = false;
};

struct NativeRollbackDriver::Data {
    struct State {
        PlayScene::LocalSnapshot scene;
        Control control;
    };
    PlayScene* scene = nullptr;
    std::shared_ptr<Load> load;
    MatchContext context;
    u8 localPeer = 0;
    AudioMode audioMode = AudioMode::Disabled;
    RollbackInputs inputs;
    LocalStateHistory<State> history;
    PlayScene::LocalSnapshot binding;
    Ledger ledger;
    Control control;
    std::vector<InputCommand> pending;
    /** Each seat's shop orders not yet admitted; the front rides every capture until then. */
    std::array<std::deque<ShopOrder>, InputCommand::kSeats> shopOrders;
    std::deque<ConsoleAction> resumedConsole;
    std::array<std::deque<InputCommand>, InputCommand::kSeats> resumedPresses;
    // Only digest-period and terminal post-tick states are retained here, not
    // another every-frame history. Correction discards the wrong suffix.
    std::map<u64, State> hashes;
    std::map<u64, std::vector<PlayScene::ConsoleReply>> consoleReplies;
    Statistics stats;
    EpochInputJournal journal;
    std::optional<u64> rebuildThrough;
    Failure failed = Failure::None;
    u64 confirmed = 0;
    bool terminalReported = false;
    bool carried = false;

    bool follower() const { return localPeer == 0 && scene != nullptr; }
    bool rosterMatches() const {
        if (scene == nullptr || !scene->isOpen() || scene->simulationTickRate() != 60) {
            return false;
        }
        std::array<bool, InputCommand::kSeats> seen{};
        for (const auto& player : scene->participants()) {
            const s32 seat = player.actor.player();
            if (seat < 0 || seat >= static_cast<s32>(seen.size()) ||
                seen[static_cast<usize>(seat)] ||
                (!player.departed && context.owners[static_cast<usize>(seat)] == 0)) {
                return false;
            }
            seen[static_cast<usize>(seat)] = true;
        }
        for (usize seat = 0; seat < seen.size(); ++seat) {
            if (!seen[seat] && context.owners[seat] != 0) {
                return false;
            }
        }
        return true;
    }
    bool fail(Failure reason) {
        if (failed == Failure::None) {
            failed = reason;
        }
        if (load) {
            load->failed = true;
        }
        return false;
    }
    bool valid() {
        const u64 audioEpoch = scene != nullptr ? scene->recordedAudioEpoch() : 0;
        const bool audioBound =
            audioEpoch == (audioMode == AudioMode::Required ? context.epoch : 0);
        return failed == Failure::None && rosterMatches() && audioBound && scene != nullptr &&
                       scene->canRestoreLocal(binding)
                   ? true
                   : fail(Failure::Binding);
    }
    bool ownsSeat(u8 seat) const {
        return scene != nullptr && failed == Failure::None && localPeer != 0 &&
               seat < context.owners.size() && context.owners[seat] == localPeer;
    }
    bool admitPending() {
        if (pending.empty() || control.terminal || terminalReported || !inputs.sampleReady()) {
            return true;
        }
        if (!resumedConsole.empty()) {
            pending.front().console = std::move(resumedConsole.front());
            resumedConsole.pop_front();
        }
        for (auto& command : pending) {
            auto& presses = resumedPresses[command.seat];
            if (presses.empty()) {
                continue;
            }
            const auto& carried = presses.front();
            command.pressedButtons |= carried.pressedButtons;
            if (carried.pressed(CommandPress::Attack)) {
                command.heldButtons |= static_cast<u32>(CommandHeld::Attack);
            }
            if (scene->dialogue().hintMenu().acceptsTopic(carried.hintTopic,
                                                          carried.hintRevision)) {
                command.hintTopic = carried.hintTopic;
                command.hintRevision = carried.hintRevision;
                command.pressedButtons &= ~static_cast<u32>(CommandPress::MenuAny);
            }
            presses.pop_front();
        }
        if (!inputs.sample(pending)) {
            return fail(Failure::Input);
        }
        for (const auto& command : pending) {
            auto& queue = shopOrders[command.seat];
            if (command.shopOrder != 0 && !queue.empty()) {
                queue.pop_front();
            }
        }
        pending.clear();
        return true;
    }
    void filterArrival(SessionInputs::Frame& frame, u64 tick) {
        const auto& camera = scene->startCamera();
        if (!camera.active()) {
            control.arrivalVotes = {};
            return;
        }
        const bool eligible = camera.mode() == StartCamera::Mode::Legacy &&
                              camera.phase() == StartCamera::Phase::Hold &&
                              camera.ticksLeft() <= StartCamera::kSkipBelow;
        // A dropped peer's seat never holds up the skip, as with the entry movie's vote.
        const auto voting = [&](usize seat) {
            return context.owners[seat] != 0 && !inputs.suspendedSeat(seat, tick);
        };
        bool unanimous = eligible;
        for (usize seat = 0; seat < frame.size(); ++seat) {
            auto& menu = frame[seat].menu;
            if (eligible && voting(seat)) {
                control.arrivalVotes[seat] =
                    control.arrivalVotes[seat] || menu.start || menu.select || menu.back;
                unanimous = unanimous && control.arrivalVotes[seat];
            }
            menu.start = menu.select = menu.back = false;
        }
        if (unanimous) {
            for (usize seat = 0; seat < frame.size(); ++seat) {
                frame[seat].menu.select = voting(seat);
            }
        }
    }
    bool step(Result& result, bool replay) {
        const u64 tick = inputs.tick();
        // A rebuild keeps history only where a correction could still reach.
        const bool keepHistory =
            !follower() &&
            (!rebuildThrough || tick + LocalStateHistory<State>::kCapacity > *rebuildThrough);
        if (control.terminal || (keepHistory && !history.capture(tick, [&](State& saved) {
                if (!scene->saveLocal(saved.scene)) {
                    return false;
                }
                saved.control = control;
                return true;
            }))) {
            return fail(Failure::Snapshot);
        }
        const auto frame = inputs.advance();
        if (!frame) {
            return fail(Failure::Input);
        }
        for (usize seat = 0; seat < context.owners.size(); ++seat) {
            if (inputs.suspendedSeat(seat, tick) && !scene->cull(static_cast<s32>(seat))) {
                return fail(Failure::Binding);
            }
        }
        SessionInputs::Frame commands;
        std::vector<ConsoleAction> console;
        for (usize seat = 0; seat < commands.size(); ++seat) {
            commands[seat] = SessionInputs::playInput(frame->commands[seat]);
            if (frame->commands[seat].pressed(CommandPress::Regroup)) {
                control.regroupAsked = true;
            }
            if (frame->commands[seat].console) {
                console.push_back(*frame->commands[seat].console);
            }
        }
        filterArrival(commands, tick);
        auto output = scene->recordStep(context.epoch, tick, 1.0 / 60, commands, console);
        if (!follower() && !output.consoleReplies.empty() &&
            (!rebuildThrough || tick > *rebuildThrough)) {
            consoleReplies[tick] = std::move(output.consoleReplies);
        }
        if (output.audio.has_value() != (audioMode == AudioMode::Required)) {
            return fail(Failure::Audio);
        }
        if (!rosterMatches()) {
            return fail(Failure::Binding);
        }
        if (output.outcome != PlayOutcome::GameOver &&
            std::ranges::any_of(scene->participants(), [&](const PlayerRuntime& player) {
                const auto seat = static_cast<usize>(player.actor.player());
                return player.departed && context.owners[seat] != 0 &&
                       !inputs.suspendedSeat(seat, tick);
            })) {
            output.outcome = PlayOutcome::Leave;
            if (output.audio) {
                // The scene gathered desires while its outcome was Running.
                // A roster departure is this driver's terminal boundary.
                output.audio->loops.clear();
            }
        }
        if (output.outcome != PlayOutcome::Running) {
            control.terminal = Terminal{tick, output.outcome};
        } else if (control.regroupAsked &&
                   scene->canRegroup(MatchContext::seatsOf(context.owners, 1).bits())) {
            control.terminal = Terminal{tick, PlayOutcome::Regroup};
        }
        if (follower()) {
            ++stats.nativeTicks;
            return (frame->predictedSeats == 0 && inputs.confirmedTick() == tick) ||
                   fail(Failure::Replay);
        }
        // Agreement restarts after the resync point; its own tick was settled by the host.
        const bool observed = !rebuildThrough || tick > *rebuildThrough;
        if ((tick % kDigestPeriod == 0 && observed) || control.terminal) {
            if (hashes.size() >= Ledger::kHistory) {
                return fail(Failure::Observation);
            }
            auto& saved = hashes[tick];
            if (!scene->saveLocal(saved.scene)) {
                return fail(Failure::Snapshot);
            }
            saved.control = control;
        }
        result.frames.push_back(
            {tick, *frame, std::move(output.journal), replay, std::move(output.audio)});
        ++stats.nativeTicks;
        stats.replayTicks += replay ? 1 : 0;
        return true;
    }
    bool correct(Result& result) {
        const auto wrong = inputs.mismatchTick();
        if (!wrong) {
            return true;
        }
        const u64 previousHead = inputs.tick();
        if (*wrong <= confirmed || previousHead - *wrong > RollbackInputs::kPredictionTicks) {
            return fail(Failure::Replay);
        }
        const auto* saved = history.find(*wrong);
        if (saved == nullptr || !scene->restoreLocal(saved->scene)) {
            return fail(Failure::Snapshot);
        }
        control = saved->control;
        history.discardAfter(*wrong);
        hashes.erase(hashes.lower_bound(*wrong), hashes.end());
        consoleReplies.erase(consoleReplies.lower_bound(*wrong), consoleReplies.end());
        if (!inputs.rewind(*wrong)) {
            return fail(Failure::Replay);
        }
        ++stats.corrections;
        stats.maxReplay = std::max(stats.maxReplay, previousHead - *wrong);
        while (inputs.tick() < previousHead && !control.terminal) {
            if (!inputs.ready() || !step(result, true)) {
                return fail(Failure::Replay);
            }
        }
        if (control.terminal && inputs.replaying() && !inputs.finishReplayAt(inputs.tick())) {
            return fail(Failure::Replay);
        }
        return true;
    }
    static void append(Result& result, Ledger::Result output) {
        result.actions.insert(result.actions.end(), std::make_move_iterator(output.actions.begin()),
                              std::make_move_iterator(output.actions.end()));
        result.unretractable.insert(result.unretractable.end(), output.unretractable.begin(),
                                    output.unretractable.end());
    }
    bool publish(Result& result) {
        SceneSoundEvents::Result audioOutput;
        const auto appendAudio = [&](SceneSoundEvents::Result output) {
            if (!output) {
                return fail(Failure::Audio);
            }
            audioOutput.actions.insert(audioOutput.actions.end(),
                                       std::make_move_iterator(output.actions.begin()),
                                       std::make_move_iterator(output.actions.end()));
            audioOutput.unretractable.insert(audioOutput.unretractable.end(),
                                             output.unretractable.begin(),
                                             output.unretractable.end());
            return true;
        };
        if (!result.frames.empty()) {
            std::vector<Ledger::Journal> journals;
            journals.reserve(result.frames.size());
            for (const auto& frame : result.frames) {
                journals.push_back(frame.journal);
            }
            auto output = ledger.replaceSuffix(context.epoch, result.frames.front().tick, journals,
                                               inputs.tick() - 1);
            if (!output) {
                return fail(Failure::Journal);
            }
            append(result, std::move(output));
            if (audioMode == AudioMode::Required) {
                std::vector<SceneSoundEvents::Frame> frames;
                frames.reserve(result.frames.size());
                for (const auto& frame : result.frames) {
                    if (!frame.audio) {
                        return fail(Failure::Audio);
                    }
                    frames.push_back(*frame.audio);
                }
                if (!appendAudio(scene->reconcileRecordedAudio(result.frames.front().tick, frames,
                                                               inputs.tick() - 1))) {
                    return false;
                }
            }
        }
        const u64 through = inputs.confirmedTick();
        if (through > confirmed) {
            auto output = ledger.confirm(context.epoch, through);
            if (!output) {
                return fail(Failure::Journal);
            }
            append(result, std::move(output));
            if (audioMode == AudioMode::Required &&
                !appendAudio(scene->confirmRecordedAudio(through))) {
                return false;
            }
            for (auto hash = hashes.begin(); hash != hashes.end() && hash->first <= through;) {
                const auto sceneDigest = scene->nativeLocalDigest(hash->second.scene);
                if (!sceneDigest) {
                    return fail(Failure::Observation);
                }
                const ConfirmedDigest value{hash->first,
                                            agreementDigest(*sceneDigest, hash->second.control)};
                if (hash->first % kDigestPeriod == 0) {
                    result.digests.push_back(value);
                }
                if (hash->second.control.terminal &&
                    hash->second.control.terminal->tick == hash->first) {
                    result.terminalDigest = value;
                }
                hash = hashes.erase(hash);
            }
            for (u64 tick = confirmed + 1; tick <= through; ++tick) {
                const auto frame = inputs.actualFrame(tick);
                if (!frame || (!journal.append(tick, *frame) &&
                               journal.through() < EpochInputJournal::kMaxFrames)) {
                    return fail(Failure::Journal);
                }
            }
            confirmed = through;
            for (auto reply = consoleReplies.begin();
                 reply != consoleReplies.end() && reply->first <= through;) {
                result.consoleReplies.insert(result.consoleReplies.end(),
                                             std::make_move_iterator(reply->second.begin()),
                                             std::make_move_iterator(reply->second.end()));
                reply = consoleReplies.erase(reply);
            }
        }
        if (audioMode == AudioMode::Required) {
            result.audio = std::move(audioOutput);
        }
        return publishTerminal(result);
    }
    bool publishTerminal(Result& result) {
        if (!terminalReported && control.terminal && control.terminal->tick <= confirmed) {
            if (!result.terminalDigest || result.terminalDigest->tick != control.terminal->tick) {
                return fail(Failure::Observation);
            }
            switch (control.terminal->outcome) {
            case PlayOutcome::Travel: result.status = Status::Travel; break;
            case PlayOutcome::GameOver: result.status = Status::GameOver; break;
            case PlayOutcome::Leave: result.status = Status::Leave; break;
            case PlayOutcome::Regroup: result.status = Status::Regroup; break;
            case PlayOutcome::Running: return fail(Failure::Replay);
            }
            terminalReported = true;
        }
        return true;
    }
    bool followTick(Result& result, const JournalFrame& frame, u64 through,
                    const ConfirmedDigest* check) {
        const u64 tick = inputs.tick();
        for (usize seat = 0; seat < context.owners.size(); ++seat) {
            if (context.owners[seat] != 0 && !inputs.adoptActual(frame[seat])) {
                return fail(Failure::Input);
            }
        }
        if (!step(result, false)) {
            return false;
        }
        if (control.terminal && tick != through) {
            return fail(Failure::Observation);
        }
        if (check) {
            const auto digest = scene->nativeAgreementDigest();
            if (!digest || agreementDigest(*digest, control) != check->digest) {
                return fail(Failure::Observation);
            }
            if (tick % kDigestPeriod == 0) {
                result.digests.push_back(*check);
            }
            if (control.terminal) {
                result.terminalDigest = *check;
            }
        }
        if (!journal.append(tick, frame)) {
            return fail(Failure::Journal);
        }
        confirmed = tick;
        result.status = Status::Advanced;
        return publishTerminal(result);
    }
};

NativeRollbackDriver::NativeRollbackDriver() : m_data(std::make_unique<Data>()) {}
NativeRollbackDriver::~NativeRollbackDriver() = default;

NativeStateDigest::Digest
NativeRollbackDriver::agreementDigest(const NativeStateDigest::Digest& scene,
                                      const Control& control) {
    const auto& [arrivalVotes, terminal, regroupAsked] = control;
    NativeStateDigest digest;
    digest.string("NativeRollbackDriver.confirmed.2");
    digest.values(scene, arrivalVotes, regroupAsked);
    digest.flag(terminal.has_value());
    if (terminal) {
        digest.fields<2>(*terminal);
    }
    return digest.finish();
}

bool NativeRollbackDriver::bind(PlayScene& scene, const MatchContext& context, u8 localPeer,
                                AudioMode audio) {
    return localPeer != 0 && bindEpoch(scene, context, localPeer, audio);
}
bool NativeRollbackDriver::bindFollower(PlayScene& scene, const MatchContext& context) {
    if (!bindEpoch(scene, context, 0, AudioMode::Required)) {
        return false;
    }
    scene.setLocalSeats(0);
    scene.setViewSeat(-1);
    scene.holdMusic(true);
    return true;
}
bool NativeRollbackDriver::bindEpoch(PlayScene& scene, const MatchContext& context, u8 localPeer,
                                     AudioMode audio) {
    if (!context.valid() || context.transition == MatchTransition::Shop || context.tickRate != 60 ||
        context.inputLead > RollbackInputs::kMaxDelay || context.epoch < m_latestEpoch ||
        (context.epoch == m_latestEpoch && !m_rebinding) ||
        scene.recordedAudioEpoch() != (audio == AudioMode::Required ? context.epoch : 0)) {
        return false;
    }
    const auto existing = std::ranges::find_if(m_loads, [&](const auto& load) {
        return load->scene == &scene && load->generation == scene.loadGeneration();
    });
    if (existing != m_loads.end() && (*existing)->failed) {
        return false;
    }
    auto candidate = std::make_unique<Data>();
    candidate->scene = &scene;
    candidate->load = existing != m_loads.end()
                          ? *existing
                          : std::make_shared<Load>(Load{&scene, scene.loadGeneration(), false});
    candidate->context = context;
    candidate->localPeer = localPeer;
    candidate->audioMode = audio;
    if (!candidate->rosterMatches() ||
        // Keep negotiated profile admission at the epoch boundary. The native
        // digest hashes retained values as-is; it must not normalize or validate
        // gameplay through a transport projection on every tick.
        std::ranges::any_of(scene.participants(),
                            [&](const PlayerRuntime& player) {
                                const auto seat = static_cast<usize>(player.actor.player());
                                return player.departed
                                           ? context.owners[seat] != 0
                                           : !CharacterProfile::capture(player.actor.save());
                            }) ||
        !(candidate->follower()
              ? candidate->inputs.openFollower(context.epoch, context.owners, context.grants)
              : candidate->inputs.open(localPeer, context.epoch, context.owners, context.grants,
                                       context.inputLead)) ||
        !scene.saveLocal(candidate->binding) || !scene.nativeAgreementDigest() ||
        !candidate->ledger.reset(context.epoch) ||
        !candidate->journal.open(context.epoch, context.owners)) {
        return false;
    }
    if (existing == m_loads.end()) {
        m_loads.push_back(candidate->load);
    }
    m_data = std::move(candidate);
    m_latestEpoch = context.epoch;
    return true;
}
bool NativeRollbackDriver::rebind(PlayScene& scene, const MatchContext& context, u8 localPeer,
                                  AudioMode audio) {
    if (context.epoch != m_latestEpoch) {
        return false;
    }
    m_rebinding = true;
    const bool bound = bind(scene, context, localPeer, audio);
    m_rebinding = false;
    return bound;
}
bool NativeRollbackDriver::restoreBinding() {
    const auto& data = *m_data;
    if (data.failed != Failure::None || data.scene == nullptr ||
        !data.scene->restoreLocal(data.binding)) {
        return false;
    }
    clear();
    return true;
}
const EpochInputJournal& NativeRollbackDriver::journal() const {
    return m_data->journal;
}
EpochInputJournal NativeRollbackDriver::retireJournal() {
    return std::exchange(m_data->journal, {});
}
std::vector<InputCommand> NativeRollbackDriver::actualInputsAfter(u64 tick) const {
    return m_data->inputs.actualAfter(tick);
}
bool NativeRollbackDriver::adopt(std::span<const InputCommand> commands) {
    auto& data = *m_data;
    if (data.follower() || data.failed != Failure::None || commands.empty()) {
        return false;
    }
    return std::ranges::all_of(
        commands, [&](const InputCommand& command) { return data.inputs.adoptActual(command); });
}
bool NativeRollbackDriver::suspend(u8 peer, u64 fromTick) {
    auto& data = *m_data;
    return data.failed == Failure::None && data.inputs.suspend(peer, fromTick, data.confirmed);
}
bool NativeRollbackDriver::observeHostReceipt(u8 peer, u64 through) {
    auto& data = *m_data;
    return data.failed == Failure::None && data.inputs.observeHostReceipt(peer, through);
}
bool NativeRollbackDriver::beginRebuild(u64 through) {
    auto& data = *m_data;
    if (data.follower() || !data.valid() || data.rebuildThrough || through == 0 ||
        data.inputs.tick() != 1) {
        return false;
    }
    data.rebuildThrough = through;
    return true;
}
bool NativeRollbackDriver::finishRebuild() {
    auto& data = *m_data;
    if (!data.rebuildThrough || data.failed != Failure::None ||
        data.inputs.tick() != *data.rebuildThrough + 1 || !data.inputs.resumeSampling()) {
        return false;
    }
    data.rebuildThrough.reset();
    return true;
}
bool NativeRollbackDriver::rebuilding() const {
    return m_data->rebuildThrough.has_value();
}
void NativeRollbackDriver::clear() {
    m_data = std::make_unique<Data>();
}

bool NativeRollbackDriver::sample(const SessionInputs::Frame& local,
                                  std::optional<ConsoleAction> console, bool regroup) {
    auto& data = *m_data;
    if (data.follower() || !data.valid()) {
        return false;
    }
    if (data.terminalReported) {
        return true;
    }
    if ((console || regroup) && (data.localPeer != 1 || (console && !console->valid()) ||
                                 !data.inputs.sampleReady() || data.control.terminal)) {
        return false;
    }
    std::vector<InputCommand> commands;
    for (usize seat = 0; seat < data.context.owners.size(); ++seat) {
        if (data.context.owners[seat] != data.localPeer) {
            continue;
        }
        const auto captured =
            data.scene->captureNativeInput(static_cast<s32>(seat), local[commands.size()]);
        // The HUD look's own pages turn on this machine's presses as they are sampled, never on
        // a tick simulated again.
        data.scene->browseHud(static_cast<s32>(seat), captured.selector);
        // Coarse analogue steps keep a steady hand's commands identical from tick to tick,
        // so peers predicting it by holding its last input are right far more often.
        commands.push_back(SessionInputs::command(captured, data.context.epoch,
                                                  data.inputs.sampleTick(),
                                                  data.context.grants[seat], static_cast<u8>(seat))
                               .steadied());
    }
    if (commands.empty() || (!data.pending.empty() && commands.size() != data.pending.size())) {
        return data.fail(Failure::Input);
    }
    for (usize index = 0; index < commands.size(); ++index) {
        auto& command = commands[index];
        const auto& orders = data.shopOrders[command.seat];
        command.shopOrder = orders.empty() ? u8{0} : static_cast<u8>(orders.front().kind);
        command.shopRow = orders.empty() ? u8{0} : orders.front().row;
        if (!command.valid()) {
            return data.fail(Failure::Input);
        }
        if (!data.pending.empty()) {
            const auto& pending = data.pending[index];
            command.console = pending.console;
            command.pressedButtons |= pending.pressedButtons;
            if (data.scene->dialogue().hintMenu().acceptsTopic(pending.hintTopic,
                                                               pending.hintRevision)) {
                command.hintTopic = pending.hintTopic;
                command.hintRevision = pending.hintRevision;
                command.pressedButtons &= ~static_cast<u32>(CommandPress::MenuAny);
            }
            if (pending.pressed(CommandPress::Attack)) {
                command.heldButtons |= static_cast<u32>(CommandHeld::Attack);
            }
        }
    }
    if (console) {
        data.resumedConsole.push_back(std::move(*console));
    }
    if (regroup) {
        commands.front().pressedButtons |= static_cast<u32>(CommandPress::Regroup);
    }
    data.pending = std::move(commands);
    // A tentative exit may disappear under an earlier correction. Preserve
    // physical taps meanwhile, but do not admit future simulation input while
    // held at that speculative boundary.
    return data.admitPending();
}
bool NativeRollbackDriver::clearPendingInput(u8 canonicalSeat) {
    auto& data = *m_data;
    if (!data.ownsSeat(canonicalSeat) || !data.valid()) {
        return false;
    }
    for (auto& command : data.pending) {
        if (command.seat == canonicalSeat) {
            auto cleared = SessionInputs::command({}, command.epoch, command.tick, command.grant,
                                                  command.seat);
            cleared.console = std::move(command.console);
            cleared.pressedButtons =
                command.pressedButtons & static_cast<u32>(CommandPress::Regroup);
            cleared.shopOrder = command.shopOrder;
            cleared.shopRow = command.shopRow;
            command = std::move(cleared);
        }
    }
    return true;
}
bool NativeRollbackDriver::queueShopOrder(u8 canonicalSeat, ShopOrder order) {
    auto& data = *m_data;
    const bool trades = order.kind == ShopOrder::Kind::Buy || order.kind == ShopOrder::Kind::Sell;
    const bool carried = trades ? order.row < InputCommand::kShopRows
                                : order.kind == ShopOrder::Kind::Leave && order.row == 0;
    if (!carried || !data.ownsSeat(canonicalSeat)) {
        return false;
    }
    auto& orders = data.shopOrders[canonicalSeat];
    if (orders.size() >= kShopOrders &&
        (trades || !data.carried || orders.back().kind == ShopOrder::Kind::Leave)) {
        return false;
    }
    orders.push_back(order);
    return true;
}
usize NativeRollbackDriver::queuedShopOrders(u8 canonicalSeat) const {
    const auto& orders = m_data->shopOrders;
    return canonicalSeat < orders.size() ? orders[canonicalSeat].size() : 0;
}
std::vector<TimedShopOrder> NativeRollbackDriver::unsimulatedShopOrders(u8 canonicalSeat) const {
    const auto& data = *m_data;
    std::vector<TimedShopOrder> result;
    if (canonicalSeat >= data.shopOrders.size()) {
        return result;
    }
    for (const auto& command : data.inputs.actualAfter(data.inputs.tick() - 1)) {
        if (command.seat == canonicalSeat && command.shopOrder != 0) {
            result.push_back({command.tick, SessionInputs::playInput(command).shopOrder});
        }
    }
    // A capture keeps its sample tick until admitted, and each admission takes one order.
    u64 tick = data.inputs.sampleTick();
    for (const auto& order : data.shopOrders[canonicalSeat]) {
        result.push_back({tick++, order});
    }
    return result;
}
std::array<std::vector<ShopOrder>, InputCommand::kSeats>
NativeRollbackDriver::takeQueuedShopOrders() {
    auto& data = *m_data;
    std::array<std::vector<ShopOrder>, InputCommand::kSeats> taken;
    for (usize seat = 0; seat < taken.size(); ++seat) {
        taken[seat].assign(data.shopOrders[seat].begin(), data.shopOrders[seat].end());
        data.shopOrders[seat].clear();
    }
    for (auto& command : data.pending) {
        command.shopOrder = command.shopRow = 0;
    }
    return taken;
}
NativeRollbackDriver::CarryOver NativeRollbackDriver::regroupCarry() const {
    const auto& data = *m_data;
    CarryOver carry;
    if (!data.terminalReported || !data.control.terminal ||
        data.control.terminal->outcome != PlayOutcome::Regroup || data.follower()) {
        return carry;
    }
    carry.epoch = data.context.epoch;
    carry.owners = data.context.owners;
    const auto remember = [&](InputCommand command) {
        command.pressedButtons &= ~static_cast<u32>(CommandPress::Regroup);
        if (command.hintTopic != 0 || command.pressedButtons != 0) {
            carry.presses[command.seat].push_back(std::move(command));
        }
    };
    for (const auto& command : data.inputs.actualAfter(data.confirmed)) {
        if (!data.ownsSeat(command.seat)) {
            continue;
        }
        if (command.console) {
            carry.console.push_back(*command.console);
        }
        if (command.shopOrder != 0) {
            carry.orders[command.seat].push_back(SessionInputs::playInput(command).shopOrder);
        }
        remember(command);
    }
    carry.console.insert(carry.console.end(), data.resumedConsole.begin(),
                         data.resumedConsole.end());
    for (usize seat = 0; seat < carry.orders.size(); ++seat) {
        auto& orders = carry.orders[seat];
        orders.insert(orders.end(), data.shopOrders[seat].begin(), data.shopOrders[seat].end());
        auto& presses = carry.presses[seat];
        presses.insert(presses.end(), data.resumedPresses[seat].begin(),
                       data.resumedPresses[seat].end());
    }
    for (const auto& command : data.pending) {
        remember(command);
    }
    return carry;
}
bool NativeRollbackDriver::resumeRegroup(CarryOver carry) {
    auto& data = *m_data;
    if (data.context.transition != MatchTransition::Regroup || data.carried ||
        data.context.sourceEpoch != carry.epoch || data.follower() || data.inputs.tick() != 1 ||
        data.inputs.sampleTick() != 1U + data.context.inputLead || data.failed != Failure::None) {
        return false;
    }
    for (auto& action : carry.console) {
        if (data.localPeer != 1 || !action.valid()) {
            return false;
        }
        if (carry.owners[action.seat] != 0 &&
            carry.owners[action.seat] == data.context.owners[action.seat]) {
            data.resumedConsole.push_back(std::move(action));
        }
    }
    for (usize seat = 0; seat < carry.orders.size(); ++seat) {
        if (carry.owners[seat] != data.localPeer || !data.ownsSeat(static_cast<u8>(seat))) {
            continue;
        }
        data.shopOrders[seat].assign(carry.orders[seat].begin(), carry.orders[seat].end());
        data.resumedPresses[seat].assign(carry.presses[seat].begin(), carry.presses[seat].end());
    }
    data.carried = true;
    return true;
}
NativeRollbackDriver::Admission
NativeRollbackDriver::submit(u8 authenticatedPeer, std::span<const InputCommand> commands) {
    auto& data = *m_data;
    if (data.failed != Failure::None) {
        return Admission::Invalid;
    }
    const auto result = data.inputs.submit(authenticatedPeer, commands);
    if (result == Admission::Conflict) {
        data.fail(Failure::Input);
    }
    return result;
}
NativeRollbackDriver::Admission NativeRollbackDriver::observePeerTick(u8 authenticatedPeer,
                                                                      u64 epoch, u64 nextTick,
                                                                      u8 transitTicks) {
    return m_data->failed == Failure::None
               ? m_data->inputs.observePeerTick(authenticatedPeer, epoch, nextTick, transitTicks)
               : Admission::Invalid;
}
NativeRollbackDriver::Result NativeRollbackDriver::advance(bool forward) {
    auto& data = *m_data;
    Result result;
    try {
        if (data.follower() || !data.valid() || !data.correct(result)) {
            result.status = Status::Failed;
            return result;
        }
        // Shipping captures devices before correction. A pending mismatch may
        // have blocked that capture's admission; once replay finishes, admit
        // the same captured sample at its original sampleTick without another
        // device poll or an avoidable extra application frame of latency.
        if (forward && !data.admitPending()) {
            result.status = Status::Failed;
            return result;
        }
        if (forward && !data.control.terminal && !data.terminalReported) {
            if (!data.rebuildThrough && data.inputs.timeSyncIdle()) {
                ++data.stats.pacingIdles;
            } else if (!data.inputs.ready()) {
                ++data.stats.stalls;
            } else if (!data.step(result, false)) {
                result.status = Status::Failed;
                return result;
            } else {
                result.status = Status::Advanced;
            }
        }
        if (data.publish(result)) {
            return result;
        }
    } catch (const std::exception&) {
        data.fail(Failure::Replay);
    }
    result.status = Status::Failed;
    result.actions.clear();
    result.digests.clear();
    result.terminalDigest.reset();
    result.unretractable.clear();
    result.audio.reset();
    return result;
}

NativeRollbackDriver::Result
NativeRollbackDriver::follow(const EpochInputJournal& journal, u64 through, u32 budget,
                             std::span<const ConfirmedDigest> expected,
                             std::chrono::steady_clock::duration slice) {
    using Clock = std::chrono::steady_clock;
    auto& data = *m_data;
    Result result;
    const auto fail = [&](Failure failure) {
        if (data.follower()) {
            data.fail(failure);
        }
        Result failed;
        failed.status = Status::Failed;
        return failed;
    };
    try {
        if (!data.follower() || !data.valid() || journal.epoch() != data.context.epoch ||
            journal.owners() != data.context.owners || through < data.confirmed ||
            through > EpochInputJournal::kMaxFrames) {
            return fail(Failure::Journal);
        }
        if (data.terminalReported && through != data.confirmed) {
            return fail(Failure::Observation);
        }
        if (through == data.confirmed || budget == 0 || slice <= Clock::duration::zero()) {
            return result;
        }
        const auto start = Clock::now();
        if (expected.size() > EpochInputJournal::kMaxFrames ||
            (!expected.empty() && (expected.front().tick == 0 ||
                                   expected.back().tick > EpochInputJournal::kMaxFrames)) ||
            std::ranges::adjacent_find(expected, std::greater_equal<>{}, &ConfirmedDigest::tick) !=
                expected.end()) {
            return fail(Failure::Observation);
        }
        const u64 limit = std::min(through, journal.through());
        auto next =
            std::ranges::lower_bound(expected, data.inputs.tick(), {}, &ConfirmedDigest::tick);
        for (u32 count = 0; count < budget && data.inputs.tick() <= limit; ++count) {
            const u64 tick = data.inputs.tick();
            const ConfirmedDigest* check = nullptr;
            if (next != expected.end() && next->tick == tick) {
                check = &*next++;
            } else if (tick == through || tick % kDigestPeriod == 0) {
                break;
            }
            const auto frame = journal.frame(tick);
            if (!frame || !data.followTick(result, *frame, through, check)) {
                return fail(Failure::Journal);
            }
            if (data.terminalReported || Clock::now() - start >= slice) {
                break;
            }
        }
        return result;
    } catch (const std::exception&) {
        return fail(Failure::Replay);
    }
}

bool NativeRollbackDriver::sampleReady() const {
    return m_data->failed == Failure::None && !m_data->control.terminal &&
           !m_data->terminalReported && m_data->inputs.sampleReady();
}
u64 NativeRollbackDriver::sampleTick() const {
    return m_data->inputs.sampleTick();
}
u64 NativeRollbackDriver::nextTick() const {
    return m_data->inputs.tick();
}
u64 NativeRollbackDriver::confirmedTick() const {
    return m_data->confirmed;
}
std::optional<u64> NativeRollbackDriver::mismatchTick() const {
    return m_data->inputs.mismatchTick();
}
std::optional<NativeRollbackDriver::Terminal> NativeRollbackDriver::tentativeTerminal() const {
    return m_data->control.terminal;
}
NativeRollbackDriver::Control NativeRollbackDriver::control() const {
    return m_data->control;
}
std::array<bool, InputCommand::kSeats> NativeRollbackDriver::arrivalVotes() const {
    return m_data->control.arrivalVotes;
}
std::span<const InputCommand> NativeRollbackDriver::redundantInputs() const {
    return m_data->inputs.redundantInputs();
}
const NativeRollbackDriver::Statistics& NativeRollbackDriver::statistics() const {
    return m_data->stats;
}
NativeRollbackDriver::Failure NativeRollbackDriver::failure() const {
    return m_data->failed;
}
} // namespace gdl::game
