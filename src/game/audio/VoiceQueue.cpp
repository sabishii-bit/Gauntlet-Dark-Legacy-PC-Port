#include "game/audio/VoiceQueue.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>

#include "engine/core/Log.h"

namespace gdl::game {

bool VoiceQueue::appendNativeDigest(NativeStateDigest& digest) const {
    digest.string("VoiceQueue.native.1");
    digest.value(m_sim);
    return digest.good();
}
bool VoiceQueue::appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& saved) const {
    if (!canRestoreLocal(saved)) {
        digest.invalidate();
        return false;
    }
    digest.string("VoiceQueue.native.1");
    digest.value(saved.m_values);
    return digest.good();
}

void VoiceQueue::saveLocal(LocalSnapshot& saved) const {
    saved.m_values = m_sim;
    saved.m_owner = m_lifetime;
    saved.m_epoch = m_localEpoch;
    saved.m_soundEpoch = m_events != nullptr ? m_events->epoch() : 0;
}
bool VoiceQueue::canRestoreLocal(const LocalSnapshot& saved) const {
    return saved.m_owner.lock() == m_lifetime && saved.m_epoch == m_localEpoch &&
           saved.m_soundEpoch == (m_events != nullptr ? m_events->epoch() : 0);
}
bool VoiceQueue::restoreLocal(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    m_sim = saved.m_values;
    m_cancellations.clear();
    return true;
}
bool VoiceQueue::equalLocal(const LocalSnapshot& left, const LocalSnapshot& right) const {
    return canRestoreLocal(left) && canRestoreLocal(right) && left.m_values == right.m_values;
}
void VoiceQueue::bind(SoundPlayer* output) {
    ++m_localEpoch;
    m_output = output;
}
void VoiceQueue::recordTo(SceneSoundEvents* events) {
    const bool changedEpoch =
        events != nullptr && m_sim.tail && !events->retains(m_sim.tail.event.epoch);
    if (events == m_events && !changedEpoch) {
        return;
    }
    if (m_events != nullptr && m_events->recording()) {
        m_events->unsupported("changing a voice queue recorder during a native tick");
    }
    if (events != nullptr) {
        if (events->epoch() == 0 || events->recording()) {
            events->unsupported("voice queue attachment requires an open idle sound epoch");
        }
        if (backlog() > 0) {
            events->unsupported("voice queue must drain before attaching another sound epoch");
        }
    }
    // A predecessor belongs to its output lifetime, not just to this queue.
    // Keep admission clocks and holds intact, but never chain a new epoch to a
    // discarded logical cue or to an earlier offline mixer handle.
    ++m_localEpoch;
    m_events = events;
    m_sim.tail = {};
    m_cancellations.clear();
    for (auto& line : m_sim.subjects) {
        line.cue = {};
        line.previous = {};
    }
    m_tail = kNoSound;
}

bool VoiceQueue::room(f32 maxWait) const {
    if (m_sim.held) {
        return false;
    }
    const f64 waiting = backlog();
    if (waiting > 0.0 && m_sim.lines.size() >= kMost) {
        return false;
    }
    return maxWait < 0.0f || waiting <= static_cast<f64>(maxWait);
}

f64 VoiceQueue::backlog() const {
    f64 remaining = 0;
    for (const auto& line : m_sim.lines) {
        if (line.looping) {
            return std::numeric_limits<f64>::infinity();
        }
        remaining += line.remainingSeconds;
    }
    return remaining;
}

f64 VoiceQueue::lengthOf(const SoundSequence& sequence) {
    return SpeechTiming::of(sequence).remainingSeconds;
}

SoundHandle VoiceQueue::queue(const SoundSequence& sequence, f32 volume, f32 pan, s32 seat) {
    if (m_sim.held || m_sim.lines.size() >= kMost) {
        return kNoSound;
    }
    const auto timing = SpeechTiming::of(sequence);
    if (!timing.playing()) {
        return kNoSound;
    }
    const auto cue = m_events ? m_events->emit(sequence, volume, pan, m_sim.tail) : SoundCueToken{};
    if (seat >= 0) {
        m_sim.subjects.push_back({m_sim.lines.size(), seat, cue, m_sim.tail});
    }
    m_sim.lines.push_back(timing);
    if (m_events != nullptr) {
        m_sim.tail = cue;
        return kNoSound;
    }
    SoundHandle handle = kNoSound;
    if (m_output != nullptr) {
        try {
            handle = m_output->playAfter(m_tail, sequence, volume, SoundCategory::Effects);
            if (handle != kNoSound && pan != 0) {
                m_output->setPan(handle, pan);
            }
        } catch (const std::exception& error) {
            // The admitted line still occupies its native simulation-time slot.
            // Optional output failure must not abort the rest of a spoken phrase.
            log::warn("Queued voice playback: {}", error.what());
        }
    }
    if (handle != kNoSound) {
        m_tail = handle;
    }
    return handle;
}

void VoiceQueue::forgetAnnouncements(s32 seat) {
    for (usize i = m_sim.subjects.size(); i != 0; --i) {
        const auto removed = m_sim.subjects[i - 1];
        if (removed.seat != seat) {
            continue;
        }
        if (removed.cue) {
            m_cancellations.push_back(removed.cue);
            if (m_sim.tail == removed.cue) {
                m_sim.tail = removed.previous;
            }
        }
        for (usize j = i; j < m_sim.subjects.size(); ++j) {
            auto& later = m_sim.subjects[j];
            --later.index;
            if (later.previous == removed.cue) {
                later.previous = removed.previous;
            }
        }
        m_sim.lines.erase(m_sim.lines.begin() + static_cast<std::ptrdiff_t>(removed.index));
        m_sim.subjects.erase(m_sim.subjects.begin() + static_cast<std::ptrdiff_t>(i - 1));
    }
}

void VoiceQueue::serviceCancellations() {
    if (m_events) {
        for (const auto& cue : m_cancellations) {
            m_events->cancelQueued(cue);
        }
    }
    m_cancellations.clear();
}

void VoiceQueue::update(f32 seconds) {
    if (!std::isfinite(seconds) || seconds <= 0) {
        return;
    }
    f64 remaining = seconds;
    usize finished = 0;
    for (auto& line : m_sim.lines) {
        if (line.looping) {
            break;
        }
        const f64 used = std::min(remaining, line.remainingSeconds);
        line.advance(used);
        remaining -= used;
        if (line.playing()) {
            break;
        }
        ++finished;
    }
    m_sim.lines.erase(m_sim.lines.begin(),
                      m_sim.lines.begin() + static_cast<std::ptrdiff_t>(finished));
    if (finished != 0) {
        std::erase_if(m_sim.subjects,
                      [finished](const auto& line) { return line.index < finished; });
        for (auto& line : m_sim.subjects) {
            line.index -= finished;
        }
    }
}

void VoiceQueue::clear() {
    ++m_localEpoch;
    m_sim.lines.clear();
    m_sim.subjects.clear();
    m_cancellations.clear();
    m_sim.tail = {};
    m_tail = kNoSound;
    m_sim.held = false;
}

} // namespace gdl::game
