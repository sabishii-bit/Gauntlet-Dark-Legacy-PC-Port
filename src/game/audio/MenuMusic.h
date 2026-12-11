#pragma once

#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "engine/audio/SoundClip.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

namespace gdl::game {

/** The front end's music: Dark Legacy's own and, beside it, each other soundtrack's main menu
 * track, set out together and looping, heard or not, so that going from one to another picks
 * the music up where it has come to. */
class MenuMusic {
public:
    /** Another soundtrack's main menu track: its id, and its stream at its own loudness. */
    struct Track {
        std::string id;
        std::shared_ptr<StreamSource> stream;
    };

    /** Starts Dark Legacy's `own` (none when null) and `others` on `player` in one call, each
     * unheard but the one `heard` names, or Dark Legacy's when that one does not play; one that
     * will not play is left out. What played before is stopped first. */
    void start(SoundPlayer& player, const SoundSequence* own, std::vector<Track> others,
               std::string_view heard);
    /** Has soundtrack `id` heard on `player`, the one the music was started on, else Dark
     * Legacy's; asked again for the same, it looks again only once the voice heard has
     * stopped. */
    void choose(SoundPlayer& player, std::string_view id);
    /** The soundtrack heard; empty while none is. */
    std::string_view heard() const;
    /** The voice heard; kNoSound while none is. */
    SoundHandle heardHandle() const;
    /** Stops every voice but the one heard and forgets them all: that one is left playing for
     * whoever adopts it, and returned. */
    SoundHandle handOver(SoundPlayer& player);
    /** Stops every voice on `player` and forgets them; with no player, only forgets. */
    void stop(SoundPlayer* player);
    bool playing() const { return !m_voices.empty(); }

private:
    static constexpr usize kNone = std::numeric_limits<usize>::max();

    struct Voice {
        std::string id;
        SoundHandle handle = kNoSound;
    };

    /** Hears the voice of what was last asked for that plays, else Dark Legacy's, else none. */
    void settle(SoundPlayer& player);
    void forget();

    std::vector<Voice> m_voices; ///< Dark Legacy's first when it plays
    usize m_heard = kNone;
    std::string m_asked; ///< what was last asked to be heard
};

} // namespace gdl::game
