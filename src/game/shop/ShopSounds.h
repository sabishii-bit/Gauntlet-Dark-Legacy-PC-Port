#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "engine/audio/SoundPlayer.h"

#include "game/characters/Party.h"
#include "game/shop/ShopSession.h"

namespace gdl::game {

/** What a look's sounds are opened for. */
struct ShopSoundsSetup {
    ShopVisit visit = ShopVisit::Level;
    std::string_view levelName; ///< the level the results are for, as the screen was given it
    bool bossLevel = false;
    std::span<const PartyMember> party;
    /** The look id of the world whose own music its caller holds under the screen; empty when
     * none. */
    std::string_view worldGame;
};

/** What a look's own game is heard saying on the results and shop screen. Only what is heard
 * changes: the screen still times every cue by Dark Legacy's own clips, so it ends on the same
 * step whatever each player hears, and a sound of the look's still playing then is cut short.
 * Each answer is three-way: nothing for Dark Legacy's own sound, `kNoSound` for silence, else
 * the handle the look's sound plays under, which the screen stops as it closes. Everything
 * plays on the output handed in. */
class ShopSounds {
public:
    virtual ~ShopSounds() = default;
    /** Asked once as the screen opens; a handle given plays in the Music category. */
    virtual std::optional<SoundHandle> startMusic(SoundPlayer& output) = 0;
    /** Whether the music of the world the screen was opened from plays on under it. */
    virtual bool keepsWorldMusic() const { return false; }
    /** One cue heard; `ShopCue::LevelGained` never comes here. */
    virtual std::optional<SoundHandle> playCue(SoundPlayer& output, const ShopEvent& event) = 0;
    /** The whole "has gained a level" line for `member`, name included, started once `after`
     * has ended (`SoundPlayer::playAfter`); the next line waits on the handle given, or on
     * `after` when this one is silent. Nothing here says Dark Legacy's whole line, never part of
     * it. A line longer than Dark Legacy's is cut short if the screen ends while it plays. */
    virtual std::optional<SoundHandle> levelGained(SoundPlayer& output, const PartyMember& member,
                                                   SoundHandle after) = 0;
    /** Asked whenever Dark Legacy's shared tally loop would start. */
    virtual std::optional<SoundHandle> startTallyLoop(SoundPlayer& /*output*/) {
        return std::nullopt;
    }
    /** Once each update, after the session's cues: for sounds of the look's own that Dark
     * Legacy has no cue for. `heard` is false while an online backlog is caught up. */
    virtual void update(SoundPlayer& /*output*/, const ShopSession& /*session*/, bool /*heard*/) {}
    /** Stops all it started that it did not hand the screen. Called once the screen has stopped
     * every handle it was given, and before this is freed. */
    virtual void stop(SoundPlayer& output) = 0;
    /** The visit of a screen kept open has ended: stop what it started, as stop does, ready to
     * be asked for another visit's music and cues; its sounds kept. */
    virtual void endVisit(SoundPlayer& output) { stop(output); }
};

} // namespace gdl::game
