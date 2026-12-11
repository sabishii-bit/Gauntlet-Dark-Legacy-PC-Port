#pragma once

#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "engine/audio/ReadAheadStream.h"
#include "engine/audio/SoundClip.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

namespace gdl::game {

/** The front end's music: Dark Legacy's own and, beside it, each other soundtrack's main menu
 * track, set out together and looping, heard or not, so that going from one to another picks
 * the music up where it has come to. The others may wait to join Dark Legacy's, as they do
 * until the title's menu opens, their openings decoded as they begin to wait so that joining
 * decodes nothing. */
class MenuMusic {
public:
    /** Another soundtrack's main menu track: its id, and its stream at its own loudness. */
    struct Track {
        std::string id;
        std::shared_ptr<StreamSource> stream;
    };

    /** Starts Dark Legacy's `own` (none when null) on `player` and keeps `others` waiting to
     * join it, each with its opening, the player's lookahead, decoded now: until they do, one of
     * them asked to be heard is heard as silence, not as Dark Legacy's. One without a stream is
     * left out, and one whose decoding throws is left out and its throw passed on once the rest
     * are decoded. What played before is stopped first. */
    void prepare(SoundPlayer& player, const SoundSequence* own, std::vector<Track> others,
                 std::string_view heard);
    /** Starts every track waiting on `player`, the one the music was prepared on, in one call
     * and each from where it stands, its opening already decoded, unheard but the one asked
     * for, or Dark Legacy's when that one does not play; one that will not play is left out. */
    void join(SoundPlayer& player);
    /** Stops every voice but Dark Legacy's and keeps their tracks waiting again, each rewound to
     * its start and its opening decoded again, as prepare decodes it. */
    void part(SoundPlayer& player);
    /** Starts Dark Legacy's `own` and `others` together: prepare, then join at once. */
    void start(SoundPlayer& player, const SoundSequence* own, std::vector<Track> others,
               std::string_view heard);
    /** Has soundtrack `id` heard on `player`, the one the music was started on, else Dark
     * Legacy's, or nothing while `id` waits; asked again for the same, it looks again only once
     * the voice heard has stopped. */
    void choose(SoundPlayer& player, std::string_view id);
    /** The soundtrack heard; empty while none is. */
    std::string_view heard() const;
    /** The voice heard; kNoSound while none is, one asked for that waits included. */
    SoundHandle heardHandle() const;
    /** Stops every voice but the one heard and forgets them all, and every track waiting: that
     * one is left playing for whoever adopts it, and returned. */
    SoundHandle handOver(SoundPlayer& player);
    /** Stops every voice on `player` and forgets them and every track waiting; with no player,
     * only forgets. */
    void stop(SoundPlayer* player);
    bool playing() const { return !m_voices.empty(); }

private:
    static constexpr usize kNone = std::numeric_limits<usize>::max();

    struct Voice {
        std::string id;
        SoundHandle handle = kNoSound;
        std::shared_ptr<ReadAheadStream> stream; ///< what it plays; none for Dark Legacy's
    };
    /** A track waiting to join. */
    struct Waiting {
        std::string id;
        std::shared_ptr<ReadAheadStream> stream;
    };

    /** Hears the voice of what was last asked for that plays, else Dark Legacy's, else none;
     * none while what was asked for waits. */
    void settle(SoundPlayer& player);
    /** Decodes each waiting track's opening not yet decoded; see prepare. */
    void readAhead(SoundPlayer& player);
    void forget();

    std::vector<Voice> m_voices;    ///< Dark Legacy's first when it plays
    std::vector<Waiting> m_waiting; ///< the others not yet started, in their order
    usize m_heard = kNone;
    std::string m_asked; ///< what was last asked to be heard
};

} // namespace gdl::game
