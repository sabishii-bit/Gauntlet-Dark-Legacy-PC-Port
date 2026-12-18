#include "game/scenes/play/PlayOutputJournal.h"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

#include "engine/core/Types.h"

#include "game/combat/PowerupFlags.h"
#include "game/players/PowerupEffects.h"

namespace gdl::game {
namespace {
constexpr u32 kShopNameSpace = 3;
constexpr u32 kTradeCue = 1;
constexpr u32 kLeaveCue = 2;
}

void PlayOutputJournal::pauseGameplaySounds() {
    if (m_session.links().haptics != nullptr) {
        m_session.links().haptics->stopRumble();
    }
    m_audio.pauseAmbience();
    m_triggerCues.pause(m_audio);
    m_combat.stopDeathSounds();
    if (m_session.world() && m_session.world()->imported()) {
        m_session.world()->imported()->pauseSounds();
    }
}

bool PlayOutputJournal::beginRecordedAudio(u64 epoch) {
    if (!m_session.isOpen() || epoch == 0 || m_outputFrame != nullptr ||
        m_audio.recordingSounds() || !m_audio.canAttachRecorder() || m_combat.hasLegacyAudio() ||
        m_triggerCues.turningSound() != kNoSound ||
        std::ranges::any_of(m_party.members(), [](const PlayerRuntime& player) {
            return player.deathHeldCry != kNoSound || player.deathHeldSuck != kNoSound;
        })) {
        return false;
    }
    m_recordedAudio.open(epoch, m_session.services().sounds);
    m_audio.recordTo(&m_recordedAudio);
    return true;
}

void PlayOutputJournal::endRecordedAudio() {
    if (m_outputFrame != nullptr) {
        throw std::logic_error("Cannot detach scene audio during a native tick");
    }
    m_recordedAudio.close();
    m_audio.recordTo(nullptr);
}

bool PlayOutputJournal::restartRecordedAudio(u64 epoch) {
    endRecordedAudio();
    m_recordedAudio.discard();
    return beginRecordedAudio(epoch);
}

SceneSoundEvents::Result PlayOutputJournal::reconcileRecordedAudio(
    u64 firstTick, std::span<const SceneSoundEvents::Frame> frames, std::optional<u64> newHead) {
    return m_recordedAudio.reconcileFrames(firstTick, frames, newHead);
}

SceneSoundEvents::Result PlayOutputJournal::confirmRecordedAudio(u64 allSeatsThrough) {
    return m_recordedAudio.confirm(allSeatsThrough);
}

void PlayOutputJournal::dispatchRecordedAudio(const SceneSoundEvents::Result& result) {
    m_recordedAudio.dispatch(result);
}

void PlayOutputJournal::serviceRecordedAudio(f32 seconds) {
    m_audio.servicePresentation(seconds);
}

void PlayOutputJournal::gatherRecordedAudio(const SessionInputs::Frame& inputs,
                                            PlayOutcome outcome) {
    if (!m_session.isOpen() || m_session.world() == nullptr || outcome != PlayOutcome::Running) {
        return;
    }
    std::vector<Vec3> listeners;
    std::vector<PortalVisitor> visitors;
    std::optional<Vec3> hourglass;
    for (usize index = 0; index < m_party.size(); ++index) {
        const auto& runtime = m_party.member(index);
        if (runtime.departed || runtime.life != PlayerLife::Standing) {
            continue;
        }
        const auto& actor = runtime.actor;
        listeners.push_back(actor.position());
        const auto player = static_cast<usize>(actor.player());
        visitors.push_back({actor.position(), actor.radius(), static_cast<s32>(index),
                            player >= inputs.size() || !inputs[player].move.any()});
        if (!hourglass && ((PowerupEffects::of(actor.save().progress().inventory).special &
                            powerup::kStopTime) != 0u)) {
            hourglass = actor.position();
        }
    }
    const auto frame = CameraFrame::of(m_cameras.presentedCamera());
    const auto* level = m_session.world()->level();
    m_audio.gatherLoops(
        listeners, {frame.position, frame.right}, level != nullptr ? level->soundVolume : 1.0f,
        m_session.switchCutscene().active() || m_travel.promotion().active() ||
            m_travel.relicCeremonyOn(),
        &m_session.world()->scene(),
        m_session.leaving() ? std::nullopt : m_travel.portals().flamePosition(visitors), hourglass);
    TriggerCues::gatherAudio(*m_session.world(), m_audio);
    m_combat.gatherAudio();
}

void play_records::RumbleCommand::execute(const PlaySceneLinks& links) const {
    if (links.haptics != nullptr) {
        links.haptics->vibrate(player, frames, feedback);
    }
}

void play_records::UnlockClassesCommand::execute(const PlaySceneLinks& links) const {
    if (links.unlocks != nullptr) {
        links.unlocks->unlockClasses(mask);
    }
}

void PlayOutputJournal::emitOutput(OutputPayload payload) {
    if (m_outputFrame == nullptr) {
        if (const auto* rumble = std::get_if<RumbleCommand>(&payload)) {
            rumble->execute(m_session.links());
        } else if (const auto* unlock = std::get_if<UnlockClassesCommand>(&payload)) {
            unlock->execute(m_session.links());
        }
        return;
    }
    OutputLedger::Event event{{}, OutputLedger::Policy::OneShot, payload, {}};
    event.id.epoch = m_outputFrame->epoch;
    event.id.tick = m_outputFrame->tick;

    event.id.emitter.generation = 1;
    if (const auto* rumble = std::get_if<RumbleCommand>(&event.payload)) {
        event.id.emitter.nameSpace = 1;
        event.id.emitter.entity = static_cast<u64>(rumble->player);
        event.id.emitter.seat = static_cast<u8>(rumble->player);
        event.id.cue = static_cast<u32>(rumble->feedback) + 1;
        event.policy = OutputLedger::Policy::OneShot;
    } else if (const auto* receipt = std::get_if<ShopReceipt>(&event.payload)) {
        event.id.emitter.nameSpace = kShopNameSpace;
        event.id.emitter.entity = receipt->seat;
        event.id.emitter.seat = receipt->seat;
        event.id.cue = receipt->leaves ? kLeaveCue : kTradeCue;
        event.policy = OutputLedger::Policy::Confirmed;
    } else {
        event.id.emitter.nameSpace = 2;
        event.id.cue = 1;
        event.policy = OutputLedger::Policy::Confirmed;
    }
    for (const auto& prior : m_outputFrame->journal->events) {
        if (prior.id.emitter == event.id.emitter && prior.id.cue == event.id.cue) {
            ++event.id.occurrence;
        }
    }
    m_outputFrame->journal->events.push_back(event);
}

bool PlayOutputJournal::dispatchOutput(const OutputLedger::Action& action) const {
    if (!m_session.isOpen() || !action.event.id.valid() || action.event.loop) {
        return false;
    }
    if (const auto* rumble = std::get_if<RumbleCommand>(&action.event.payload)) {
        if (action.kind != OutputLedger::ActionKind::Present ||
            action.event.policy != OutputLedger::Policy::OneShot || rumble->player < 0 ||
            rumble->player >= PlaySessionContext::kPlayerCount) {
            return false;
        }
        rumble->execute(m_session.links());
    } else if (const auto* unlock = std::get_if<UnlockClassesCommand>(&action.event.payload)) {
        if (action.kind != OutputLedger::ActionKind::Commit ||
            action.event.policy != OutputLedger::Policy::Confirmed) {
            return false;
        }
        unlock->execute(m_session.links());
    } else if (std::holds_alternative<ShopReceipt>(action.event.payload)) {
        return action.kind == OutputLedger::ActionKind::Commit &&
               action.event.policy == OutputLedger::Policy::Confirmed;
    }
    return true;
}

void PlayOutputJournal::updateAmbience() {
    std::vector<Vec3> listeners;
    listeners.reserve(m_party.size());
    for (const PlayerRuntime& runtime : m_party.members()) {
        if (!runtime.departed && runtime.life == PlayerLife::Standing) {
            listeners.push_back(runtime.actor.position());
        }
    }
    const CameraFrame frame = CameraFrame::of(m_cameras.presentedCamera());
    const LevelInfo* level = m_session.world()->level();
    m_audio.updateAmbience(listeners, AmbientEar{frame.position, frame.right},
                           level != nullptr ? level->soundVolume : 1.0f,
                           m_session.switchCutscene().active() || m_travel.promotion().active() ||
                               m_travel.relicCeremonyOn(),
                           &m_session.world()->scene());
    std::optional<Vec3> hourglass;
    for (const auto& runtime : m_party.members()) {
        if (!runtime.departed && runtime.life == PlayerLife::Standing &&
            (PowerupEffects::of(runtime.actor.save().progress().inventory).special &
             powerup::kStopTime) != 0) {
            hourglass = runtime.actor.position();
            break;
        }
    }
    m_audio.updateHourglass(hourglass, {frame.position, frame.right});
    m_audio.updateMusicAreas(listeners, &m_session.world()->scene());
}

void PlayOutputJournal::offerSoundtracks() {
    std::vector<LevelSoundscape::Soundtrack> tracks;
    LevelSoundtracks* offered = m_session.links().soundtracks;

    if (offered != nullptr && m_session.world() != nullptr &&
        m_session.world()->imported() == nullptr && !m_session.world()->ref().name.empty()) {
        const std::string& level = m_session.world()->ref().name;
        for (SoundtrackOffer& offer : offered->offers(level)) {
            if (!offer.usable()) {
                continue;
            }
            if (std::shared_ptr<StreamSource> track = offered->open(offer.id, level)) {
                tracks.push_back({.id = std::move(offer.id), .track = std::move(track)});
            }
        }
    }
    m_audio.offerSoundtracks(std::move(tracks));
}

void PlayOutputJournal::settleSoundtrack(bool force) {
    const std::string_view asked =
        m_session.services().config != nullptr
            ? m_session.services().config->audio.soundtrackFor(kDarkLegacySoundtrack)
            : kDarkLegacySoundtrack;
    if (!force && asked == m_soundtrack) {
        return;
    }
    m_soundtrack = asked;

    m_audio.chooseSoundtrack(asked);
}

void PlayOutputJournal::suspendForImport() {
    endRecordedAudio();
    pauseGameplaySounds();
    m_audio.suspend();
    m_audio.releaseSounds();
}

void PlayOutputJournal::resumeAfterImport() {
    m_audio.startMusic(m_session.services().assets, m_session.world()->level() != nullptr
                                                        ? m_session.world()->level()->musicVolume
                                                        : 1.0f);
    m_audio.releaseSounds();
}
}
