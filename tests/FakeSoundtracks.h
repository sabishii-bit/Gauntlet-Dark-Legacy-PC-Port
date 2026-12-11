#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/audio/AudioStream.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundtracks.h"

namespace gdl::test {

/** A soundtrack's track as a test plays it: one endless tone, `value` loud, at the mixer's own
 * rate, that counts what is read of it and each rewind. */
class ToneTrack final : public StreamSource {
public:
    /** What has been asked of a tone, kept apart from it so a test reads it once the tone is a
     * player's. */
    struct Counts {
        usize frames = 0; ///< every frame read
        u32 rewinds = 0;
    };
    static constexpr u32 kRate = 48000;

    explicit ToneTrack(f32 value = 0.25f) : m_value(value) {}

    AudioStreamDesc desc() const override { return {.sampleRate = kRate, .channels = 2}; }
    bool read(std::vector<f32>& out, usize frames) override {
        counts->frames += frames;
        out.insert(out.end(), frames * 2, m_value);
        return true;
    }
    void rewind() override { ++counts->rewinds; }

    std::shared_ptr<Counts> counts = std::make_shared<Counts>();

private:
    f32 m_value;
};

/** Soundtracks of a test's own for the main menu: `titles` as offered, each opened as a tone
 * but `refused`, which opens as nothing, and `throwing`, whose opening throws; every id opened is
 * kept, and each tone's counts by its id. Those in `ownSelection` have character selection music
 * of their own, a tone `selectionTone` loud but for `refusedSelection` and `throwingSelection`;
 * every id asked about is kept apart. They offer nothing for a level. */
class FakeSoundtracks final : public game::LevelSoundtracks {
public:
    /** An installed soundtrack `id` whose main menu music is found. */
    static game::SoundtrackOffer usable(std::string id) {
        return {
            .id = std::move(id), .label = "soundtrack.fake", .installed = true, .hasTrack = true};
    }

    std::vector<game::SoundtrackOffer> offers(std::string_view /*level*/) override { return {}; }
    std::shared_ptr<StreamSource> open(std::string_view /*id*/,
                                       std::string_view /*level*/) override {
        return nullptr;
    }
    std::vector<game::SoundtrackOffer> titleOffers() override {
        ++titleAsks;
        return titles;
    }
    std::shared_ptr<StreamSource> openTitle(std::string_view id) override {
        opened.emplace_back(id);
        if (id == refused) {
            return nullptr;
        }
        if (id == throwing) {
            throw std::runtime_error("unreadable music");
        }
        auto track = std::make_shared<ToneTrack>(tone);
        counts.insert_or_assign(std::string(id), track->counts);
        return track;
    }
    game::SelectionMusic openSelection(std::string_view id) override {
        selectionsOpened.emplace_back(id);
        if (!ownSelection.contains(id)) {
            return {};
        }
        if (id == refusedSelection) {
            return {.own = true};
        }
        if (id == throwingSelection) {
            throw std::runtime_error("unreadable selection music");
        }
        auto track = std::make_shared<ToneTrack>(selectionTone);
        selectionCounts.insert_or_assign(std::string(id), track->counts);
        return {.own = true, .track = std::move(track)};
    }

    std::vector<game::SoundtrackOffer> titles;
    std::string refused;  ///< the id whose music will not open
    std::string throwing; ///< the id whose music throws as it opens
    f32 tone = 0.25f;     ///< how loud each tone is
    std::vector<std::string> opened;
    std::map<std::string, std::shared_ptr<ToneTrack::Counts>, std::less<>> counts; ///< the last
    u32 titleAsks = 0;
    std::set<std::string, std::less<>> ownSelection; ///< those with selection music of their own
    std::string refusedSelection;                    ///< the id whose selection music will not open
    std::string throwingSelection; ///< the id whose selection music throws as it opens
    f32 selectionTone = 0.125f;    ///< how loud each selection tone is
    std::vector<std::string> selectionsOpened;
    std::map<std::string, std::shared_ptr<ToneTrack::Counts>, std::less<>> selectionCounts;
};

} // namespace gdl::test
