#include "game/scenes/play/PlayOutputFacade.h"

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
constexpr u32 kImportedAudioNameSpace = 4;
}

bool play_records::ImportedSoundCommand::operator==(const ImportedSoundCommand& other) const {
    return frame == other.frame || (frame && other.frame && frame->matches(*other.frame));
}

void play_records::ImportedSoundCommand::describe(NativeStateDigest& digest) const {
    digest.flag(frame != nullptr);
    if (frame) {
        frame->describe(digest);
    }
}

void PlayOutputFacade::disconnect() {
    if (m_haptics) {
        m_haptics->stopRumble();
    }
    bindReceivers(nullptr, nullptr, nullptr);
}

void PlayOutputFacade::playImportedSounds() {
    if (m_world && m_level.services().sounds && m_world->imported()) {
        const Vec3 listener = m_party.empty() ? m_cameras.simulationCamera().position
                                              : m_party.members().front().actor.position();
        m_world->imported()->playSounds(*m_level.services().sounds, listener);
        if (const auto duck = m_world->imported()->ambientMusicDuck()) {
            m_audio.duckAmbientMusic(duck->seconds, duck->scale);
        }
    }
}

void PlayOutputFacade::pauseGameplaySounds() {
    if (m_haptics != nullptr) {
        m_haptics->stopRumble();
    }
    m_audio.pauseAmbience();
    m_triggerCues.pause(m_audio);
    m_combat.stopDeathSounds();
    if (m_world && m_world->imported()) {
        m_world->imported()->pauseSounds();
    }
}

bool PlayOutputFacade::beginRecordedAudio(u64 epoch) {
    if (!m_level.isOpen() || epoch == 0 || m_outputFrame != nullptr || m_audio.recordingSounds() ||
        !m_audio.canAttachRecorder() || m_combat.hasLegacyAudio() ||
        m_triggerCues.turningSound() != kNoSound ||
        std::ranges::any_of(m_party.members(), [](const PlayerRuntime& player) {
            return player.deathHeldCry != kNoSound || player.deathHeldSuck != kNoSound;
        })) {
        return false;
    }
    m_recordedAudio.open(epoch, m_level.services().sounds);
    m_audio.recordTo(&m_recordedAudio);
    if (m_world && m_world->imported()) {
        m_world->imported()->setSoundRecording(true);
    }
    return true;
}

void PlayOutputFacade::endRecordedAudio() {
    if (m_outputFrame != nullptr) {
        throw std::logic_error("Cannot detach scene audio during a native tick");
    }
    m_recordedAudio.close();
    m_audio.recordTo(nullptr);
    if (m_world && m_world->imported()) {
        m_world->imported()->setSoundRecording(false);
    }
}

bool PlayOutputFacade::restartRecordedAudio(u64 epoch) {
    endRecordedAudio();
    m_recordedAudio.discard();
    return beginRecordedAudio(epoch);
}

SceneSoundEvents::Result PlayOutputFacade::reconcileRecordedAudio(
    u64 firstTick, std::span<const SceneSoundEvents::Frame> frames, std::optional<u64> newHead) {
    return m_recordedAudio.reconcileFrames(firstTick, frames, newHead);
}

SceneSoundEvents::Result PlayOutputFacade::confirmRecordedAudio(u64 allSeatsThrough) {
    return m_recordedAudio.confirm(allSeatsThrough);
}

void PlayOutputFacade::dispatchRecordedAudio(const SceneSoundEvents::Result& result) {
    m_recordedAudio.dispatch(result);
}

void PlayOutputFacade::serviceRecordedAudio(f32 seconds) {
    m_audio.servicePresentation(seconds);
}

void PlayOutputFacade::gatherRecordedAudio(const SessionInputs::Frame& inputs,
                                           PlayOutcome outcome) {
    if (m_level.isOpen() && m_world && m_world->imported()) {
        const Vec3 listener = m_party.empty() ? m_cameras.simulationCamera().position
                                              : m_party.members().front().actor.position();
        if (auto frame = m_world->imported()->recordSounds(listener)) {
            emitOutput(play_records::ImportedSoundCommand{std::move(frame)});
        }
    }
    if (!m_level.isOpen() || m_world == nullptr || outcome != PlayOutcome::Running) {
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
    const auto* level = m_world->level();
    m_audio.gatherLoops(
        listeners, {frame.position, frame.right}, level != nullptr ? level->soundVolume : 1.0f,
        m_travel.switchCutscene().active() || m_travel.promotion().active() ||
            m_travel.relicCeremonyOn(),
        &m_world->scene(),
        m_travel.leaving() ? std::nullopt : m_travel.portals().flamePosition(visitors), hourglass);
    TriggerCues::gatherAudio(*m_world, m_audio);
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

void PlayOutputFacade::emitOutput(OutputPayload payload) {
    if (m_outputFrame == nullptr) {
        if (const auto* rumble = std::get_if<RumbleCommand>(&payload)) {
            rumble->execute({.haptics = m_haptics});
        } else if (const auto* unlock = std::get_if<UnlockClassesCommand>(&payload)) {
            unlock->execute({.unlocks = m_unlocks});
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
    } else if (std::holds_alternative<play_records::ImportedSoundCommand>(event.payload)) {
        event.id.emitter.nameSpace = kImportedAudioNameSpace;
        event.id.cue = 1;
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

bool PlayOutputFacade::dispatchOutput(const OutputLedger::Action& action) const {
    if (!m_level.isOpen() || !action.event.id.valid() || action.event.loop) {
        return false;
    }
    if (const auto* rumble = std::get_if<RumbleCommand>(&action.event.payload)) {
        if (action.kind != OutputLedger::ActionKind::Present ||
            action.event.policy != OutputLedger::Policy::OneShot || rumble->player < 0 ||
            rumble->player >= PlayLevelContext::kPlayerCount) {
            return false;
        }
        rumble->execute({.haptics = m_haptics});
    } else if (const auto* unlock = std::get_if<UnlockClassesCommand>(&action.event.payload)) {
        if (action.kind != OutputLedger::ActionKind::Commit ||
            action.event.policy != OutputLedger::Policy::Confirmed) {
            return false;
        }
        unlock->execute({.unlocks = m_unlocks});
    } else if (std::holds_alternative<ShopReceipt>(action.event.payload)) {
        return action.kind == OutputLedger::ActionKind::Commit &&
               action.event.policy == OutputLedger::Policy::Confirmed;
    } else if (const auto* sounds =
                   std::get_if<play_records::ImportedSoundCommand>(&action.event.payload)) {
        if (action.kind != OutputLedger::ActionKind::Commit ||
            action.event.policy != OutputLedger::Policy::Confirmed ||
            action.event.id.emitter.nameSpace != kImportedAudioNameSpace ||
            action.event.id.epoch != m_recordedAudio.epoch() || !sounds->frame || !m_world ||
            !m_world->imported()) {
            return false;
        }
        if (auto* output = m_level.services().sounds) {
            m_world->imported()->dispatchSounds(*output, *sounds->frame);
            if (const auto duck = m_world->imported()->ambientMusicDuck()) {
                m_audio.duckAmbientMusic(duck->seconds, duck->scale);
            }
        }
    }
    return true;
}

void PlayOutputFacade::updateAmbience() {
    std::vector<Vec3> listeners;
    listeners.reserve(m_party.size());
    for (const PlayerRuntime& runtime : m_party.members()) {
        if (!runtime.departed && runtime.life == PlayerLife::Standing) {
            listeners.push_back(runtime.actor.position());
        }
    }
    const CameraFrame frame = CameraFrame::of(m_cameras.presentedCamera());
    const LevelInfo* level = m_world->level();
    m_audio.updateAmbience(listeners, AmbientEar{frame.position, frame.right},
                           level != nullptr ? level->soundVolume : 1.0f,
                           m_travel.switchCutscene().active() || m_travel.promotion().active() ||
                               m_travel.relicCeremonyOn(),
                           &m_world->scene());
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
    m_audio.updateMusicAreas(listeners, &m_world->scene());
}

void PlayOutputFacade::offerSoundtracks() {
    std::vector<LevelSoundscape::Soundtrack> tracks;
    LevelSoundtracks* offered = m_soundtracks;

    if (offered != nullptr && m_world != nullptr && m_world->imported() == nullptr &&
        !m_world->ref().name.empty()) {
        const std::string& level = m_world->ref().name;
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

void PlayOutputFacade::settleSoundtrack(bool force) {
    const std::string_view asked =
        m_level.services().config != nullptr
            ? m_level.services().config->audio.soundtrackFor(kDarkLegacySoundtrack)
            : kDarkLegacySoundtrack;
    if (!force && asked == m_soundtrack) {
        return;
    }
    m_soundtrack = asked;

    m_audio.chooseSoundtrack(asked);
}

void PlayOutputFacade::suspendForImport() {
    endRecordedAudio();
    pauseGameplaySounds();
    m_audio.suspend();
    m_audio.releaseSounds();
}

void PlayOutputFacade::resumeAfterImport() {
    m_audio.startMusic(m_level.services().assets,
                       m_world->level() != nullptr ? m_world->level()->musicVolume : 1.0f);
    m_audio.releaseSounds();
}
}
