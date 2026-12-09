#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

namespace gdl::game {

/** The music of a Legends world: its stage's own track and, beside it, each other soundtrack's
 * track for the same stage. All start together and loop, heard or not, so that whichever is
 * listened to is as far along as the rest, and going from one to another picks the music up
 * where the world has come to. */
class LegendsWorldMusic {
public:
    /** A track to play: its soundtrack's id, its stream, and the loudness it is given. */
    struct Track {
        std::string id;
        std::shared_ptr<StreamSource> stream;
        f32 volume = 1.0f;
    };

    /** Starts `tracks` on `player`, the first the world's own, whose id is also the game the
     * world's choice of soundtrack is saved under; the own alone is heard until another is
     * chosen. One with no stream, or that will not play, is left out. False, with nothing
     * playing, when the world's own is. */
    bool start(SoundPlayer& player, std::vector<Track> tracks);
    /** Forgets the tracks: their player stops them. */
    void clear();
    bool playing() const { return !m_voices.empty(); }
    /** The id of the world's own soundtrack; empty while nothing plays. */
    std::string_view game() const;
    /** Has soundtrack `id`'s track heard on `player`, the one they were started on, or the
     * world's own when `id` names none that plays. */
    void choose(SoundPlayer& player, std::string_view id);
    /** The soundtrack heard; empty while nothing plays. */
    std::string_view heard() const;

private:
    struct Voice {
        std::string id;
        SoundHandle handle = kNoSound;
        f32 volume = 1.0f;
    };
    std::vector<Voice> m_voices; ///< the world's own first
    usize m_heard = 0;
    std::string m_asked; ///< what choose was last given
};

} // namespace gdl::game
