#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace gdl {
class StreamSource;
}

namespace gdl::game {

/** The text id of the name of Dark Legacy's own soundtrack on the Soundtrack settings page. */
inline constexpr std::string_view kDarkLegacySoundtrackLabel = "soundtrack.darkLegacy";

/** A soundtrack a level's music may be taken from. */
struct SoundtrackOffer {
    std::string id;         ///< as the settings name it
    std::string label;      ///< the text id of its name
    bool installed = false; ///< whether this installation holds it and this build can play it
    /** Whether it has a track for the level asked about; as `installed` with no level named. */
    bool hasTrack = false;

    /** Whether choosing it is heard where it was asked about. */
    bool usable() const { return installed && hasTrack; }
    bool operator==(const SoundtrackOffer&) const = default;
};

/** The soundtracks to choose among where the game stands, for the Soundtrack page. */
struct SoundtrackChoices {
    /** The game whose worlds the choice is for and is saved under (AudioConfig::soundtracks):
     * the one the level in play belongs to, Dark Legacy with none open. Its own soundtrack
     * shares its id, and is what it plays until another is chosen. */
    std::string game;
    /** Every soundtrack in the order listed, the game's own among them, each as it stands for
     * the level in play. */
    std::vector<SoundtrackOffer> offers;
};

/** What character selection plays for a soundtrack. */
struct SelectionMusic {
    /** Whether it has music of its own there, installed, in place of its main menu music. */
    bool own = false;
    /** That music, ready to loop from its start at its own loudness; null, with one log line
     * from the opener, when it would not open. */
    std::shared_ptr<StreamSource> track;
};

/** The soundtracks the optional expansions offer for Dark Legacy's levels, its main menu and its
 * character selection, and their tracks. Nothing is looked for until asked. */
class LevelSoundtracks {
public:
    virtual ~LevelSoundtracks() = default;
    /** The soundtracks besides Dark Legacy's own offered for `level`, the level's name in the
     * catalogue ("G1"), or for no level in particular when it is empty, installed or not, in
     * the order the menu lists them; each ask looks on disk afresh. */
    virtual std::vector<SoundtrackOffer> offers(std::string_view level) = 0;
    /** Soundtrack `id`'s track for `level`, ready to loop from its start at its own loudness;
     * null, with one log line from the opener when a track that should open does not, when it
     * has none. */
    virtual std::shared_ptr<StreamSource> open(std::string_view id, std::string_view level) = 0;
    /** The soundtracks besides Dark Legacy's own offered for the main menu, installed or not,
     * in the order the menu lists them; each has a track where its main menu music is found.
     * Each ask looks on disk afresh. */
    virtual std::vector<SoundtrackOffer> titleOffers() = 0;
    /** Soundtrack `id`'s main menu music, ready to loop from its start at its own loudness;
     * null when it has none, with one log line from the opener when one that should open does
     * not. */
    virtual std::shared_ptr<StreamSource> openTitle(std::string_view id) = 0;
    /** What character selection plays for soundtrack `id`: not `own` where its main menu music
     * plays on there, or where nothing of its own is installed. */
    virtual SelectionMusic openSelection(std::string_view id) = 0;
};

} // namespace gdl::game
