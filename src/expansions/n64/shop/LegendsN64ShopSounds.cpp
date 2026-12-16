#include "expansions/n64/shop/LegendsN64ShopSounds.h"

#include <algorithm>
#include <array>
#include <memory>
#include <utility>

#include "engine/audio/SoundClip.h"

#include "expansions/n64/audio/LegendsAudioMix.h"
#include "expansions/n64/audio/N64LegendsStream.h"
#include "expansions/n64/scenes/LegendsN64Music.h"
#include "expansions/n64/shop/LegendsN64ShopLook.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/audio/AnnouncementSubject.h"
#include "game/characters/Progression.h"
#include "game/players/PickupVoices.h"

namespace gdl::game {

namespace {

constexpr s32 kCounts = 3;
constexpr usize kReadFrames = 4096;

std::optional<usize> seatOf(s32 player) {
    return player >= 0 && player < 4 ? std::optional{static_cast<usize>(player)} : std::nullopt;
}

} // namespace

std::optional<u16> LegendsN64ShopSounds::cueEffect(ShopCue cue) {
    switch (cue) {
    case ShopCue::Select: return kAcceptEffect;
    case ShopCue::CursorNext: return kNextEffect;
    case ShopCue::CursorPrevious: return kPreviousEffect;
    case ShopCue::Bought: return kBoughtEffect;
    case ShopCue::Sold: return kSoldEffect;
    case ShopCue::Refused: return kRefusedEffect;
    case ShopCue::LevelGained:
    case ShopCue::InventoryShown: return std::nullopt; // the N64 has no inventory page
    }
    return std::nullopt;
}

u32 LegendsN64ShopSounds::levelPhrase(s32 entryLevel, s32 level) {
    for (usize rank = kRankLevels.size(); rank-- > 0;) {
        if (entryLevel < kRankLevels[rank] && level >= kRankLevels[rank]) {
            return kRankPhrases[rank];
        }
    }
    return kLevelPhrase;
}

s32 LegendsN64ShopSounds::countsDone(const LegendsTallyLines& lines) {
    return static_cast<s32>(std::ranges::count_if(
        lines, [](const LegendsTallyLine& line) { return line.started && line.fraction >= 1; }));
}

LegendsN64ShopSounds::CountStep LegendsN64ShopSounds::countStep(std::optional<s32> before,
                                                                s32 done) {
    if (before && done <= *before) {
        return {};
    }
    // FUN_e081509c: a count ending stops its effect and stings, the next starts afresh.
    return {.stopsCount = before.has_value(),
            .stings = before.has_value(),
            .startsCount = done < kCounts};
}

bool LegendsN64ShopSounds::open(const std::filesystem::path& nativeRoot,
                                const ShopSoundsSetup& setup) {
    m_visit = setup.visit;
    // A visit from the N64's own Tower plays on over its song, as Sumner's shop does.
    m_keepsWorldMusic = setup.visit != ShopVisit::Level && setup.worldGame == kLegendsN64HudStyle;
    constexpr std::array<u32, 11> kPlayed{kCountEffect,   kCountedEffect,  kAcceptEffect,
                                          kNextEffect,    kPreviousEffect, kBoughtEffect,
                                          kSoldEffect,    kRefusedEffect,  kLevelUpEffect,
                                          kTalliedEffect, kClosedEffect};
    if (!m_effects.openN64(nativeRoot, kPlayed)) {
        return false;
    }
    m_speech.openN64(nativeRoot); // without it Dark Legacy says a level gained
    if (!m_keepsWorldMusic) {
        if (const auto song = legendsN64SongForLevel(kTowerStage)) {
            auto stream = std::make_shared<N64LegendsStream>();
            if (stream->open(nativeRoot / "audio", *song)) {
                m_song =
                    legends_audio_mix::prepare(std::move(stream), legends_audio_mix::Source::Music);
            }
        }
    }
    return true;
}

void LegendsN64ShopSounds::startSong(SoundPlayer& output) {
    if (m_song != nullptr && m_songHandle == kNoSound) {
        if (std::exchange(m_songPlayed, true)) {
            m_song->rewind();
        }
        m_songHandle = output.playStream(m_song, true, 1.0f, SoundCategory::Music);
    }
}

std::optional<SoundHandle> LegendsN64ShopSounds::startMusic(SoundPlayer& output) {
    if (m_keepsWorldMusic) {
        return kNoSound;
    }
    if (m_song == nullptr) {
        return std::nullopt;
    }
    if (m_visit == ShopVisit::Level) {
        return kNoSound; // the N64 stops its level's song for the tally (e0042614)
    }
    startSong(output);
    return m_songHandle != kNoSound ? std::optional{m_songHandle} : std::nullopt;
}

std::optional<SoundHandle> LegendsN64ShopSounds::playCue(SoundPlayer& output,
                                                         const ShopEvent& event) {
    const auto effect = cueEffect(event.cue);
    if (!effect) {
        return std::nullopt;
    }
    if (const auto seat = seatOf(event.player); seat && event.cue == ShopCue::Select) {
        // A press while a seat still counts ends its counts; the next update stops the effect.
        Count& count = m_counts.at(*seat);
        count.skipped = !count.done || *count.done < kCounts;
    }
    const SoundHandle handle = m_effects.play(output, *effect);
    if (handle == kNoSound) {
        return std::nullopt;
    }
    m_started.push_back(handle);
    return handle;
}

std::unique_ptr<SoundClip>
LegendsN64ShopSounds::render(const std::shared_ptr<StreamSource>& source) {
    if (source == nullptr) {
        return nullptr;
    }
    const AudioStreamDesc desc = source->desc();
    if (desc.sampleRate == 0 || desc.channels == 0) {
        return nullptr;
    }
    auto clip = std::make_unique<SoundClip>();
    clip->sampleRate = desc.sampleRate;
    clip->channels = desc.channels;
    const auto most = static_cast<usize>(kLongestLine * desc.sampleRate) * desc.channels;
    while (clip->samples.size() < most && source->read(clip->samples, kReadFrames)) {
    }
    clip->samples.resize(std::min(clip->samples.size(), most));
    if (clip->samples.empty()) {
        return nullptr;
    }
    return clip;
}

const SoundClip* LegendsN64ShopSounds::sting() {
    if (!m_sting) {
        m_sting = render(m_effects.source(kLevelUpEffect));
    }
    return m_sting->get();
}

const SoundClip* LegendsN64ShopSounds::words(const LegendsSpeechCue& cue) {
    auto found = m_words.find(cue.clips);
    if (found == m_words.end()) {
        found = m_words.emplace(cue.clips, render(m_speech.source(cue))).first;
    }
    return found->second.get();
}

std::optional<LegendsSpeechCue> LegendsN64ShopSounds::phrase(const PartyMember& member,
                                                             s32 entryLevel) const {
    if (!m_speech.opened()) {
        return std::nullopt;
    }
    const CharacterSave& save = member.save;
    const s32 level = experienceLevel(save.experience());
    const AnnouncementSubject subject{save.character, save.color, PickupVoices::carriesPojo(save)};
    return m_speech.resolve(levelPhrase(entryLevel, level), subject, level);
}

std::optional<SoundHandle> LegendsN64ShopSounds::levelGained(SoundPlayer& output,
                                                             const PartyMember& member,
                                                             SoundHandle after) {
    const s32 level = experienceLevel(member.save.experience());
    const auto seat = seatOf(member.player);
    const s32 entry = seat && m_entryLevels.at(*seat) ? *m_entryLevels.at(*seat) : level - 1;
    const auto cue = phrase(member, entry);
    if (!cue) {
        return std::nullopt; // Pojo, Sumner and the classes the N64 never had
    }
    const SoundClip* const said = words(*cue);
    if (said == nullptr) {
        return std::nullopt;
    }
    // The effect and the phrase start together: the effect is played, the phrase queued.
    if (const SoundClip* const effect = sting()) {
        SoundSequence shot;
        shot.steps.push_back({.clip = effect});
        if (const SoundHandle handle = output.playAfter(after, shot); handle != kNoSound) {
            m_started.push_back(handle);
        }
    }
    SoundSequence line;
    line.steps.push_back({.clip = said});
    const SoundHandle handle = output.playAfter(after, line);
    if (handle == kNoSound) {
        return std::nullopt;
    }
    m_started.push_back(handle);
    return handle;
}

std::optional<SoundHandle> LegendsN64ShopSounds::startTallyLoop(SoundPlayer& /*output*/) {
    return kNoSound; // each seat counts in its own voice, in update
}

void LegendsN64ShopSounds::update(SoundPlayer& output, const ShopSession& session, bool heard) {
    std::erase_if(m_started, [&](SoundHandle started) { return !output.isPlaying(started); });
    bool seated = false;
    bool counting = false;
    for (const ShopLane& lane : session.lanes()) {
        const auto seat = seatOf(lane.member.player);
        if (!seat) {
            continue;
        }
        if (!m_entryLevels.at(*seat)) {
            // Rendered now, not in the frame the level panel opens on.
            if (const auto cue = phrase(lane.member, lane.entryLevel);
                cue && !lane.member.fallen &&
                lane.entryLevel != experienceLevel(lane.member.save.experience())) {
                words(*cue);
                sting();
            }
        }
        m_entryLevels.at(*seat) = lane.entryLevel;
        seated = seated || !lane.member.fallen;
        Count& count = m_counts.at(*seat);
        if (lane.phase != ShopPhase::Tally || lane.member.fallen) {
            // A count cut short by leaving the tally ends without its sting.
            output.stop(count.effect);
            count.effect = kNoSound;
            count.skipped = false;
            continue;
        }
        counting = true;
        const s32 done = countsDone(legendsTallyLines(
            lane.tally, LegendsN64ShopLook::tallyWeights(lane.tally.results().totals)));
        if (std::exchange(count.skipped, false)) {
            output.stop(count.effect);
            count.effect = kNoSound;
            count.done = done;
            continue;
        }
        const CountStep step = countStep(count.done, done);
        count.done = done;
        if (step.stopsCount) {
            output.stop(count.effect);
            count.effect = kNoSound;
        }
        if (step.stings && heard) {
            if (const SoundHandle sting = m_effects.play(output, kCountedEffect);
                sting != kNoSound) {
                m_started.push_back(sting);
            }
        }
        if (step.startsCount && heard) {
            count.effect = m_effects.play(output, kCountEffect);
        }
    }
    // e0042614 leaves the tally once every seat waits: a sting, then the Tower and its song.
    if (m_visit == ShopVisit::Level && seated && !counting && !m_tallied) {
        m_tallied = true;
        if (heard) {
            if (const SoundHandle tallied = m_effects.play(output, kTalliedEffect);
                tallied != kNoSound) {
                m_started.push_back(tallied);
            }
        }
        if (!m_keepsWorldMusic) {
            startSong(output);
        }
    }
    // And once every seat has left the shop: this sting outlives the screen, as the N64's
    // outlives its panels, and holds nothing of this object's.
    const bool shopped = m_visit == ShopVisit::Level || m_visit == ShopVisit::Shop;
    if (shopped && seated && session.finished() && !m_closed) {
        m_closed = true;
        if (heard) {
            m_effects.play(output, kClosedEffect);
        }
    }
}

void LegendsN64ShopSounds::stop(SoundPlayer& output) {
    // The clips are this object's: nothing it started may outlive it.
    for (const SoundHandle handle : m_started) {
        output.stop(handle);
    }
    m_started.clear();
    for (Count& count : m_counts) {
        output.stop(count.effect);
        count = {};
    }
    output.stop(m_songHandle);
    m_songHandle = kNoSound;
    m_sting.reset();
    m_words.clear();
}

void LegendsN64ShopSounds::endVisit(SoundPlayer& output) {
    stop(output);
    m_tallied = false;
    m_closed = false;
    m_entryLevels = {};
}

} // namespace gdl::game
