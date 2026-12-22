#include <algorithm>
#include <array>
#include <tuple>
#include <utility>

#include "engine/io/NativeStateDigest.h"
#include "engine/platform/Paths.h"

#include "expansions/n64/level/LegendsTraps.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/MissileTarget.h"

namespace gdl::game {

std::vector<LegendsFixtureEvent> LegendsSceneAdapter::takeFixtureEvents() {
    return std::exchange(m_fixtureEvents, {});
}

std::vector<LegendsSoundEvent> LegendsSceneAdapter::takeSounds() {
    return std::exchange(m_soundEvents, {});
}

void LegendsLevel::affectArea(const ImportedAreaDamage& apply) {
    // New blasts are authored by fixture strikes, including chains caused by a
    // prior blast. Their clocks/hit lists remain native; health is always GDL's.
    const auto admit = [&] {
        for (auto& event : m_world.adapter()->takeFixtureEvents()) {
            m_blasts.emplace_back(event, m_trapDamageScale);
        }
    };
    admit();
    // admit() grows m_blasts at the end of each pass, so the index is re-checked.
    // NOLINTNEXTLINE(modernize-loop-convert)
    for (usize i = 0; i < m_blasts.size(); ++i) {
        auto& blast = m_blasts[i];
        const auto area = blast.step(0);
        const auto& event = blast.event();
        const bool poison = event.kind == LegendsFixtureEvent::Kind::Poison;
        if (area && area->radius > 0) {
            for (const auto& visitor : m_visitors) {
                if (const auto damage = blast.touch(visitor)) {
                    const Vec3 direction = blast.push(visitor);
                    // Dreamcast StartExplosion 8c0d6e00 passes DMG_POISONGAS
                    // (0x800), not DMG_LOW. Adding the latter made Levitation
                    // discard a cloud that still overlaps the player's body.
                    // Keep the independently decoded N64 contact policy intact.
                    const u32 impactFlags =
                        poison && platform() == LegendsPlatform::Dreamcast
                            ? damage::kGas
                            : damage::kLow | (poison ? 0U : damage::kFire | damage::kKnockDown);
                    m_hazardHits.push_back(
                        {visitor.player, *damage, false, poison, {impactFlags, direction}});
                }
            }
            if (apply) {
                // Native flags use a different layout. Do not forward them to
                // GDL's fire/explosion/knockdown/poison damage dispatcher.
                apply(area->position, area->radius, area->damage, poison ? 0x800U : 0x421U,
                      blast.reachedOpponents());
            }
            // Native PTrap/PCon thresholds use physical damage only. In
            // particular, poison can ignite an explosive (threshold 1) without
            // destroying wooden barrels (threshold 6) with its elemental part.
            for (const auto& target : targets()) {
                auto& reached = blast.reachedFixtures();
                if (!target.valid() || !target.damageable ||
                    std::ranges::find(reached, target.id) != reached.end()) {
                    continue;
                }
                const MissileTarget body{target.id, target.base, target.radius, target.height,
                                         target.surface};
                if (body.touches(area->position, area->radius)) {
                    reached.push_back(target.id);
                    strike(target.id,
                           blast.physicalDamageAt(target.base + Vec3{0, target.height * .5f, 0}),
                           0x400U, event.player);
                }
            }
        }
        admit(); // May reallocate m_blasts: no reference above survives this point.
    }
}

std::vector<ImportedHazardHit> LegendsLevel::takeHazardHits() {
    for (const auto& hit : m_world.adapter()->takeTrapHits()) {
        if (hit.player < m_trapArmor.size()) {
            const bool nativeArmor = platform() == LegendsPlatform::N64;
            m_hazardHits.push_back(
                {hit.player,
                 nativeArmor ? legendsTrapDamage(hit.damage, m_trapArmor[hit.player]) : hit.damage,
                 hit.pierces, false, hit.impact, nativeArmor});
        }
    }
    return std::exchange(m_hazardHits, {});
}

bool LegendsLevel::playOpponentSound(std::string_view name, const Vec3& /*position*/) {
    return platform() == LegendsPlatform::Dreamcast ? playDreamcastOpponentSound(name)
                                                    : playN64OpponentSound(name);
}

struct LegendsLevel::SoundFrame final : ImportedSoundFrame {
    struct Voice {
        u32 token = 0;
        f32 volume = 1;
        u32 id = 0;
        bool operator==(const Voice&) const = default;
        template <class Digest> friend void visitNativeState(Digest& digest, const Voice& voice) {
            digest.template fields<3>(voice);
        }
    };

    LegendsPlatform platform{};
    Vec3 attention{0};
    bool departing = false;
    bool deathDrain = false;
    bool entry = false;
    bool deathAdvice = false;
    f32 seconds = 0;
    std::string_view openingVoice;
    std::optional<u32> exitReminder;
    std::vector<u32> runeAnnouncements;
    std::vector<u32> obeliskSpeech;
    std::vector<u32> visitVoices;
    std::vector<u32> opponentSounds;
    std::vector<Voice> loops;
    std::vector<Voice> effects;
    std::optional<Voice> ambient;
    std::optional<f32> musicScale;

    auto values() const {
        return std::tie(platform, attention, departing, deathDrain, entry, deathAdvice, seconds,
                        openingVoice, exitReminder, runeAnnouncements, obeliskSpeech, visitVoices,
                        opponentSounds, loops, effects, ambient, musicScale);
    }
    bool matches(const ImportedSoundFrame& other) const override {
        const auto* sounds = dynamic_cast<const SoundFrame*>(&other);
        return sounds != nullptr && values() == sounds->values();
    }
    void describe(NativeStateDigest& digest) const override { digest.value(values()); }
};

void LegendsLevel::clearPendingSounds() {
    m_soundSeconds = 0;
    m_deathAdviceSpeechPending = false;
    m_opponentSounds.clear();
    m_dreamcastRuneAnnouncements.clear();
    m_visitVoices.clear();
}

LegendsLevel::SoundFrame LegendsLevel::collectSounds(const Vec3& listener) {
    SoundFrame frame;
    frame.platform = platform();
    frame.attention = cameraAttention().value_or(listener);
    frame.departing = m_destination.has_value();
    frame.deathDrain = m_deathDrainContact;
    frame.seconds = std::exchange(m_soundSeconds, 0.0F);
    frame.entry = m_cameraReady && std::exchange(m_entrySpeechPending, false);
    frame.deathAdvice = std::exchange(m_deathAdviceSpeechPending, false);
    frame.openingVoice = std::exchange(m_openingVoice, {});
    frame.opponentSounds = std::exchange(m_opponentSounds, {});
    frame.runeAnnouncements = std::exchange(m_dreamcastRuneAnnouncements, {});
    frame.visitVoices = std::exchange(m_visitVoices, {});
    frame.obeliskSpeech = m_world.adapter()->takeObeliskSpeech();
    if (frame.departing && !std::exchange(m_exitSpeechPlayed, true)) {
        frame.exitReminder = m_exitReminder;
    }
    if (frame.platform == LegendsPlatform::Dreamcast && !frame.departing) {
        const auto sourcePosition = [&](u32 index) -> std::optional<Vec3> {
            const auto binding =
                std::ranges::find(m_dreamcastAmbientSources, index, &AmbientSource::nativeIndex);
            const auto* movement = m_world.adapter()->dreamcastWorldMotion();
            if (binding == m_dreamcastAmbientSources.end() || movement == nullptr) {
                return {};
            }
            return Vec3{movement->transform(binding->owner) * Vec4{binding->position, 1}};
        };
        if (const auto desired = m_dreamcastAmbient.request(frame.attention, sourcePosition)) {
            frame.ambient =
                SoundFrame::Voice{desired->token, desired->volume, desired->nativeIndex};
            frame.musicScale = desired->musicScale;
        }
    }
    const auto audible = [&](const Vec3& position, LegendsSoundRoute route) {
        if (route == LegendsSoundRoute::Global) {
            return 1.0f;
        }
        return std::clamp((70.0f - glm::distance(listener, position)) / 50.0f, 0.0f, 1.0f);
    };
    for (const auto& loop : m_world.adapter()->soundLoops()) {
        if (const f32 volume = audible(loop.position, loop.route); volume > 0) {
            frame.loops.push_back({loop.token, volume, loop.id});
        }
    }
    for (const auto& cue : m_world.adapter()->takeSounds()) {
        if (const f32 volume = audible(cue.position, cue.route); volume > 0) {
            frame.effects.push_back({cue.token, volume});
        }
    }
    return frame;
}

std::shared_ptr<const ImportedSoundFrame> LegendsLevel::recordSounds(const Vec3& listener) {
    return std::make_shared<const SoundFrame>(collectSounds(listener));
}

void LegendsLevel::dispatchSounds(SoundPlayer& output, const ImportedSoundFrame& frame) {
    if (const auto* sounds = dynamic_cast<const SoundFrame*>(&frame);
        sounds && sounds->platform == platform()) {
        presentSounds(output, *sounds);
    }
}

void LegendsLevel::playSounds(SoundPlayer& output, const Vec3& listener) {
    if (!m_recordSounds) {
        presentSounds(output, collectSounds(listener));
    }
}

void LegendsLevel::presentSounds(SoundPlayer& output, const SoundFrame& frame) {
    if (m_soundOutput && m_soundOutput != &output) {
        stopSounds();
    }
    m_soundOutput = &output;
    m_dreamcastVisit.playSounds(output, m_dreamcastSounds, frame.visitVoices);
    if (frame.deathDrain && m_deathDrainSound == kNoSound) {
        m_deathDrainSound = m_sounds.play(output, 1);
    } else if (!frame.deathDrain && m_deathDrainSound != kNoSound) {
        output.stop(m_deathDrainSound);
        m_deathDrainSound = kNoSound;
    }
    m_speech.update(output, frame.seconds);
    m_entrySpeechDue |= frame.entry;
    if (platform() == LegendsPlatform::Dreamcast) {
        if (m_entrySpeechDue && (!m_entrySpeechAwaitQueue || !m_dreamcastSpeech.playing(output))) {
            m_entrySpeechAwaitQueue = false;
            m_entrySpeechDue = false;
            m_dreamcastSpeech.enqueue(output, m_dreamcastSpeech.entryCue());
        }
        for (const u32 count : frame.runeAnnouncements) {
            m_dreamcastSpeech.enqueue(output, LegendsDreamcastSpeech::runestoneCue(count));
        }
        if (const auto voice = m_dreamcastAnnouncements.bannerVoice(frame.openingVoice)) {
            m_dreamcastSpeech.enqueue(output, std::array{*voice});
        }
    }
    if (platform() == LegendsPlatform::N64 && m_entrySpeechDue &&
        (!m_entrySpeechAwaitQueue || (!m_speech.playing(output) && m_speech.pendingCount() == 0))) {
        m_entrySpeechAwaitQueue = false;
        m_entrySpeechDue = false;
        if (const auto cue = m_speech.entryCue(paths::utf8(m_directory.filename()))) {
            m_speech.enqueue(output, *cue);
        }
    }
    for (const auto identity : frame.obeliskSpeech) {
        if (const auto cue = m_speech.obeliskCue(identity)) {
            m_speech.enqueue(output, *cue);
        }
    }
    if (frame.deathAdvice && m_speech.deathAdvice()) {
        m_speech.enqueue(output, m_speech.deathAdvice()->speech);
    }
    if (frame.exitReminder) {
        m_speech.enqueueDeparture(output, *frame.exitReminder);
    }
    m_ambientMusicDuck.reset();
    if (platform() == LegendsPlatform::Dreamcast) {
        const auto& desired = frame.ambient;
        if (!desired || m_dreamcastAmbientIndex != desired->id) {
            output.stop(m_dreamcastAmbientHandle);
            m_dreamcastAmbientHandle = kNoSound;
            m_dreamcastAmbientIndex.reset();
        }
        if (desired) {
            if (!output.isPlaying(m_dreamcastAmbientHandle)) {
                m_dreamcastAmbientHandle =
                    m_dreamcastSounds.play(output, desired->token, desired->volume);
                m_dreamcastAmbientIndex = desired->id;
            } else {
                output.setVolume(m_dreamcastAmbientHandle, desired->volume);
            }
            if (frame.musicScale) {
                m_ambientMusicDuck =
                    MusicDuck{LegendsDreamcastAmbient::kMusicDuckHold, *frame.musicScale};
            }
        }
    }
    const auto ambience = m_ambient.update(frame.attention, frame.departing);
    std::erase_if(m_ambientSounds, [&](const MotionSound& sound) {
        const auto desired =
            std::ranges::find(ambience, sound.id, &LegendsAmbientVoice::nativeIndex);
        // A finite native macro stays admitted until leaving its zone. Restarting
        // every ended handle would turn one-shot ambience into a fabricated loop.
        if (desired == ambience.end()) {
            output.stop(sound.handle);
            return true;
        }
        return false;
    });
    for (const auto& desired : ambience) {
        const auto active =
            std::ranges::find(m_ambientSounds, desired.nativeIndex, &MotionSound::id);
        if (active == m_ambientSounds.end()) {
            const auto handle = m_sounds.play(output, desired.token, desired.volume);
            if (handle != kNoSound) {
                m_ambientSounds.push_back({desired.nativeIndex, handle});
            }
        } else {
            output.setVolume(active->handle, desired.volume);
        }
    }
    std::erase_if(m_motionSounds, [&](const MotionSound& sound) {
        const auto desired = std::ranges::find(frame.loops, sound.id, &SoundFrame::Voice::id);
        const bool playing = output.isPlaying(sound.handle);
        if (!playing || desired == frame.loops.end()) {
            if (playing) {
                output.stop(sound.handle);
            }
            return true;
        }
        return false;
    });
    for (const auto& desired : frame.loops) {
        auto active = std::ranges::find(m_motionSounds, desired.id, &MotionSound::id);
        if (active == m_motionSounds.end()) {
            const auto handle = playNativeSound(output, desired.token, desired.volume, true);
            if (handle != kNoSound) {
                m_motionSounds.push_back({desired.id, handle});
            }
        } else {
            output.setVolume(active->handle, desired.volume);
        }
    }
    std::erase_if(m_soundHandles, [&](SoundHandle handle) { return !output.isPlaying(handle); });
    for (const u32 token : frame.opponentSounds) {
        const auto handle = playNativeSound(output, token);
        if (handle != kNoSound) {
            m_soundHandles.push_back(handle);
        }
    }
    for (const auto& cue : frame.effects) {
        const auto handle = playNativeSound(output, cue.token, cue.volume);
        if (handle != kNoSound) {
            m_soundHandles.push_back(handle);
        }
    }
}

void LegendsLevel::playTransporterSound() {
    const auto token = platform() == LegendsPlatform::Dreamcast
                           ? dreamcastTransporterSound(m_dreamcastRealm)
                           : std::optional<u32>{LegendsN64TransporterAdapter::kSound};
    if (token) {
        m_opponentSounds.push_back(*token);
    }
}

SoundHandle LegendsLevel::playNativeSound(SoundPlayer& output, u32 token, f32 volume, bool loop) {
    return platform() == LegendsPlatform::Dreamcast
               ? m_dreamcastSounds.play(output, token, volume, loop)
               : m_sounds.play(output, token, volume, loop);
}

bool LegendsLevel::announcerBusy() const {
    if (m_soundOutput == nullptr) {
        return false;
    }
    return platform() == LegendsPlatform::Dreamcast
               ? m_dreamcastSpeech.playing(*m_soundOutput)
               : m_speech.playing(*m_soundOutput) || m_speech.pendingCount() != 0;
}

void LegendsLevel::continueSpeechFrom(LegendsLevel& previous) {
    if (!continueDreamcastSpeechFrom(previous)) {
        continueN64SpeechFrom(previous);
    }
}

void LegendsLevel::servicePreservedSpeech(f32 seconds) {
    if (m_soundOutput) {
        m_speech.update(*m_soundOutput, seconds);
    }
    // Dreamcast finite phrases are already queued in the long-lived SoundPlayer.
    // Do not run level clocks or restart fixture loops behind results/shop menus.
}

void LegendsLevel::pauseSounds() {
    if (m_soundOutput) {
        m_soundOutput->stop(m_deathDrainSound);
        m_speech.update(*m_soundOutput, 0, true);
        for (const auto& sound : m_motionSounds) {
            m_soundOutput->stop(sound.handle);
        }
    }
    m_deathDrainSound = kNoSound;
    m_motionSounds.clear();
}

void LegendsLevel::silenceScenery() {
    pauseSounds();
    if (m_soundOutput) {
        m_soundOutput->stop(m_dreamcastAmbientHandle);
        for (const auto& sound : m_ambientSounds) {
            m_soundOutput->stop(sound.handle);
        }
        for (const auto handle : m_soundHandles) {
            m_soundOutput->stop(handle);
        }
    }
    m_soundHandles.clear();
    m_opponentSounds.clear();
    m_ambientSounds.clear();
    m_dreamcastAmbientHandle = kNoSound;
    m_dreamcastAmbientIndex.reset();
    m_ambientMusicDuck.reset();
}

void LegendsLevel::stopSounds() {
    m_dreamcastVisit.stopSounds();
    silenceScenery();
    if (m_soundOutput) {
        m_speech.stop(*m_soundOutput);
        m_dreamcastSpeech.stop(*m_soundOutput);
    }
    m_soundOutput = nullptr;
    m_entrySpeechDue = false;
    clearPendingSounds();
    if (!m_recordSounds) {
        m_deathDrainContact = false;
    }
}

} // namespace gdl::game
