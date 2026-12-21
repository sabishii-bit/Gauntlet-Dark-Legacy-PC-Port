#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/audio/SoundClip.h"
#include "engine/core/Types.h"

#include "game/audio/AnnouncementSubject.h"

namespace gdl::game {

/** A record of 1ST_READ.BIN's help table (0x8c14f900, 36 bytes a record) whose voice word
 * (+0x18) is a sound of the ENGLISH announcer's bank, bank 1 of AUD_DATA.ROM. */
struct DreamcastHelpVoice {
    s32 record = 0;
    std::string_view name;
};

/**
 * The Dreamcast's in-game announcer for the help lines Dark Legacy's narrator would speak in a
 * Dreamcast level. FUN_8c0e3420 hands a shown record's voice word to FUN_8c0e0fa0, which says
 * most lines plain (FUN_8c0dc560 at 224) and a few after the player's name: FUN_8c0ddc40 to
 * FUN_8c0dda60 for colour, class, S_HAS and the line. The words are decoded from the ENGLISH
 * bank as the level loads, so resolution never reads or decodes. A request it cannot voice
 * whole is refused, and Dark Legacy's narrator says it, name included.
 */
class LegendsDreamcastAnnouncements {
public:
    static constexpr f32 kVolume = 224.0f / 255.0f; ///< 0xe0 at 8c0e10a6 and 8c0ddbf2
    /** The 65 records the ENGLISH bank voices, in record order. */
    static std::span<const DreamcastHelpVoice> helpVoices();

    /** Decodes the words it can say from the disc beside the extraction's `nativeRoot`; false
     * where the directory or the ENGLISH bank is not there. */
    bool load(const std::filesystem::path& nativeRoot);
    bool loaded() const { return m_cache != nullptr; }
    /**
     * The disc's announcer for Dark Legacy's narrator `lines`:
     * - one line a help record voices, said plain, unless FUN_8c0e0fa0 leads it with the
     *   player's name (S_NOWIT 0x10028, S_SHRINKVOX 0x10045, S_POJOVOX 0x10063, S_GAINEDLEVEL
     *   0x1007c), which a plain line would drop;
     * - S_HAS and a line FUN_8c0e0fa0 hands to FUN_8c0ddc40 (0x1002a..0x10041,
     *   0x10044..0x1004a, 0x1007c), said as that composes it: `subject`'s names
     *   (dreamcastSpeakerNames), S_HAS, the line;
     * - none for anything else, or for a word the bank lacks.
     * Its steps borrow this object's decoded words.
     */
    std::optional<SoundSequence> resolve(std::span<const std::string_view> lines,
                                         std::optional<AnnouncementSubject> subject = {}) const;
    std::optional<u32> bannerVoice(std::string_view name) const;

private:
    struct Cache;
    std::shared_ptr<const Cache> m_cache;
};

/** The ENGLISH bank's names FUN_8c0dda60 says before a line: Pojo alone as S_POJO2 while
 * carried, else the colour's and the class's S_<code>2; none for a class the Dreamcast has no
 * name for or a colour past its four. */
std::optional<std::vector<std::string>> dreamcastSpeakerNames(s32 character, s32 color, bool pojo);

} // namespace gdl::game
