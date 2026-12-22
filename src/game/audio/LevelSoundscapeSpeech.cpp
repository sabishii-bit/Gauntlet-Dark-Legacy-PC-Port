#include <array>
#include <exception>
#include <stdexcept>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"

namespace gdl::game {
SoundHandle LevelSoundscape::playPromotion(std::string_view name, SoundHandle after) {
    u32 sound = 0;
    if (m_output != nullptr || m_events != nullptr) {
        if (SoundSet* bank = promotionBankOf(name, sound)) {
            return track(playSequence(bank->sequence(sound), 1, 0, after));
        }
    }
    return after;
}

SoundHandle LevelSoundscape::narrate(std::string_view name, Narrator which, SoundHandle after) {
    if (m_output == nullptr && m_events == nullptr) {
        return kNoSound;
    }
    u32 sound = 0;
    if (SoundSet* bank = narrationBankOf(name, which, sound)) {
        return track(playSequence(bank->sequence(sound), 1, 0, after));
    }
    return kNoSound;
}

SoundSet* LevelSoundscape::narrationBankOf(std::string_view name, Narrator which, u32& sound) {
    for (SoundSet* bank : {&m_narrator, &m_narratorSecond}) {
        if (const auto found = bank->find(name); found.has_value()) {
            sound = *found;
            return bank;
        }
        if (which == Narrator::Primary) {
            break;
        }
    }
    return nullptr;
}

SoundSet* LevelSoundscape::promotionBankOf(std::string_view name, u32& sound) {
    if (const auto found = m_promotions.find(name)) {
        sound = *found;
        return &m_promotions;
    }
    if (SoundSet* bank = bankOf(name, sound)) {
        return bank;
    }

    return narrationBankOf(name, Narrator::Primary, sound);
}

LevelSoundscape::Speech LevelSoundscape::speech(SoundSet& bank, u32 sound, const Speech& after) {
    const auto sequence = bank.sequence(sound);
    Speech result = after;
    const auto timing = SpeechTiming::of(sequence);
    result.timing.append(timing);
    if (m_events != nullptr) {
        if (!timing.playing()) {
            return after;
        }
        if (after.handle != kNoSound && !after.cue) {
            m_events->unsupported("speech chain lacks its logical predecessor cue");
        }
        result.cue = m_events->emit(sequence, 1, 0, after.cue);
        result.handle = kNoSound;
        return result;
    }
    if (m_output != nullptr) {

        try {
            const auto handle =
                m_output->playAfter(after.handle, sequence, 1.0f, SoundCategory::Effects);
            if (handle != kNoSound) {
                result.handle = handle;
            }
            track(handle);
        } catch (const std::exception& e) {
            log::warn("Tower: speech output: {}", e.what());
        }
    }
    return result;
}

LevelSoundscape::Speech LevelSoundscape::speechNamed(std::string_view name, const Speech& after) {
    u32 sound = 0;
    SoundSet* bank = bankOf(name, sound);
    if (bank != nullptr) {
        try {
            return speech(*bank, sound, after);
        } catch (const SceneSoundEvents::Unsupported&) {
            throw;
        } catch (const std::exception& e) {
            log::warn("Tower: sound {}: {}", name, e.what());
        }
    }
    return after;
}

LevelSoundscape::Speech LevelSoundscape::speechFrom(SoundSet& bank, std::string_view name) {
    const auto found = bank.find(name);
    return found ? speech(bank, *found, {}) : Speech{};
}

LevelSoundscape::Speech LevelSoundscape::speechPromotion(std::string_view name,
                                                         const Speech& after) {
    u32 sound = 0;
    SoundSet* bank = promotionBankOf(name, sound);
    return bank != nullptr ? speech(*bank, sound, after) : after;
}

LevelSoundscape::Speech LevelSoundscape::speechNarration(std::string_view name, Narrator which) {
    u32 sound = 0;
    SoundSet* bank = narrationBankOf(name, which, sound);
    return bank != nullptr ? speech(*bank, sound, {}) : Speech{};
}

bool LevelSoundscape::narrationRoom(f32 maxWait) const {
    return m_narration.room(maxWait);
}

f64 LevelSoundscape::narrationBacklog() const {
    return m_narration.backlog();
}

void LevelSoundscape::bindAnnouncements(AnnouncementResolver resolver) {
    requirePresentation("binding an announcement adapter during a native tick");
    if (m_events != nullptr || m_narration.backlog() != 0) {
        throw std::logic_error("announcement adapters require an idle offline soundscape");
    }
    ++m_localEpoch;
    m_announcements = std::move(resolver);
}

SoundHandle LevelSoundscape::queueNarration(std::string_view name, Narrator which,
                                            std::optional<AnnouncementSubject> subject) {
    const auto seat = subject ? subject->seat : -1;
    if (m_announcements && !m_narration.held()) {
        const std::array lines{name};
        if (const auto sequence = m_announcements(lines, subject)) {
            return track(m_narration.queue(*sequence, 1, 0, seat));
        }
    }
    return queueNarrationFallback(name, which, seat);
}

SoundHandle LevelSoundscape::queueNarrationFallback(std::string_view name, Narrator which,
                                                    s32 seat) {
    for (SoundSet* bank : {&m_narrator, &m_narratorSecond}) {
        if (const auto found = bank->find(name); found.has_value()) {
            return queue(*bank, *found, seat);
        }
        if (which == Narrator::Primary) {
            return kNoSound;
        }
    }

    u32 sound = 0;
    if (SoundSet* bank = bankOf(name, sound); bank != nullptr) {
        return queue(*bank, sound, seat);
    }
    return kNoSound;
}

SoundHandle LevelSoundscape::queueNarrationFrom(SoundSet& bank, std::string_view name, s32 seat) {
    const auto found = bank.find(name);
    return found.has_value() ? queue(bank, *found, seat) : kNoSound;
}

SoundHandle LevelSoundscape::queue(SoundSet& bank, u32 sound, s32 seat) {
    return track(m_narration.queue(bank.sequence(sound), 1.0f, 0, seat));
}

bool LevelSoundscape::announce(SoundSet& characterBank, std::string_view name, bool pojo,
                               std::span<const std::string_view> lines, f32 maxWait,
                               std::optional<AnnouncementSubject> subject) {
    if (!narrationRoom(maxWait)) {
        return false;
    }
    const auto seat = subject ? subject->seat : -1;
    if (m_announcements && subject) {
        subject->pojo = pojo;
        if (const auto sequence = m_announcements(lines, subject)) {
            track(m_narration.queue(*sequence, 1, 0, seat));
            return true;
        }
    }
    if (pojo) {
        queueNarrationFallback(kPojoName, Narrator::Either, seat);
    } else {
        queueNarrationFrom(characterBank, name, seat);
    }
    for (const std::string_view line : lines) {
        queueNarrationFallback(line, Narrator::Either, seat);
    }
    return true;
}

void LevelSoundscape::updateNarration(f32 seconds) {
    m_narration.update(seconds);
    m_barks.update(seconds);
}

bool LevelSoundscape::barkRoom(f32 maxWait) const {
    return m_barks.room(maxWait);
}

SoundHandle LevelSoundscape::bark(SoundSet& bank, std::string_view name, f32 volume, f32 maxWait) {
    const auto found = bank.find(name);
    if (!found.has_value() || !m_barks.room(maxWait)) {
        return kNoSound;
    }
    return track(m_barks.queue(bank.sequence(*found), volume));
}

SoundHandle LevelSoundscape::barkNamed(std::string_view name, f32 volume, f32 maxWait) {
    u32 sound = 0;
    SoundSet* bank = bankOf(name, sound);
    if (bank == nullptr || !m_barks.room(maxWait)) {
        return kNoSound;
    }
    return track(m_barks.queue(bank->sequence(sound), volume));
}

void LevelSoundscape::forgetAnnouncements(s32 seat) {
    m_narration.forgetAnnouncements(seat);
}
}
