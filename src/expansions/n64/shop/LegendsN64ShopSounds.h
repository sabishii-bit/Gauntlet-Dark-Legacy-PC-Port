#pragma once

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "engine/audio/SoundClip.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

#include "expansions/n64/audio/LegendsSounds.h"
#include "expansions/n64/audio/LegendsSpeech.h"
#include "expansions/shared/shop/LegendsTally.h"
#include "game/shop/ShopSounds.h"

namespace gdl::game {

/**
 * What the N64 game says on its tally and shop panels (Transitions.bin's screens 0x28 and
 * 0x15), heard on Dark Legacy's results and shop with the N64 look. The tally is silent but
 * for each seat's count (effect 6 while a count runs, 0x3f as it ends); once every seat has
 * left it the Tower's song plays, which the N64 never stops on its way to the shop. Presses
 * are the panels' own effects, and a level gained is the effect and the phrase game.bin says
 * as experience is awarded (FUN_e004d2b0). Dark Legacy's own sound is heard for the
 * inventory's glass, and for a level gained by one the N64 has no name for.
 */
class LegendsN64ShopSounds final : public ShopSounds {
public:
    static constexpr u16 kCountEffect = 6;        ///< FUN_e081509c, as each count starts
    static constexpr u16 kCountedEffect = 0x3f;   ///< FUN_e081509c, as each count ends
    static constexpr u16 kAcceptEffect = 0x17;    ///< A on any panel (table e0801dc0)
    static constexpr u16 kNextEffect = 0x125;     ///< down the shop's list (e0806e5c)
    static constexpr u16 kPreviousEffect = 0x126; ///< up it (e0806e5e)
    static constexpr u16 kBoughtEffect = 0x7b;    ///< FUN_e0812d2c, a purchase
    static constexpr u16 kSoldEffect = 0x7a;      ///< FUN_e0812d2c, a sale
    static constexpr u16 kRefusedEffect = 299;    ///< FUN_e0812d2c, a trade refused
    static constexpr u16 kLevelUpEffect = 0x4f;   ///< FUN_e004d2b0, before its phrase
    static constexpr u16 kTalliedEffect = 0x9f;   ///< e0042614, as every seat leaves the tally
    static constexpr u16 kClosedEffect = 0x5d;    ///< e0042614, as every seat leaves the shop
    /** The phrase groups FUN_e004d2b0 says of a level reached: colour, class and a rank at
     * 10, 25, 50 and 75 (groups 2, 3, 4 and 0 of e007cc2c), else colour, class and one word
     * (group 1). */
    static constexpr u32 kLevelPhrase = 0x4001;
    static constexpr std::array<s32, 4> kRankLevels{10, 25, 50, 75};
    static constexpr std::array<u32, 4> kRankPhrases{0x4002, 0x4003, 0x4004, 0x4000};
    /** The Tower's stage, whose song the shop plays over (level table e006c468). */
    static constexpr std::string_view kTowerStage = "tower2";
    /** The longest a level-up effect or phrase is heard. */
    static constexpr f64 kLongestLine = 12.0;

    /** The panel effect `cue` plays; none where Dark Legacy's own is heard. */
    static std::optional<u16> cueEffect(ShopCue cue);
    /** The phrase said of a climb from `entryLevel` to `level`: the highest rank reached on
     * the way, else the plain one. */
    static u32 levelPhrase(s32 entryLevel, s32 level);
    /** How many of a tally's counts have ended. */
    static s32 countsDone(const LegendsTallyLines& lines);
    /** What a seat hears as its counts ended go from `before` (none before it is first seen)
     * to `done`. */
    struct CountStep {
        bool stopsCount = false; ///< the running count's effect ends
        bool stings = false;     ///< one 0x3f, however many counts ended at once
        bool startsCount = false;
        bool operator==(const CountStep&) const = default;
    };
    static CountStep countStep(std::optional<s32> before, s32 done);

    /** Opens the N64's sounds under the extraction's `nativeRoot` for the screen `setup`
     * describes; false where its effects are not there. */
    bool open(const std::filesystem::path& nativeRoot, const ShopSoundsSetup& setup);

    std::optional<SoundHandle> startMusic(SoundPlayer& output) override;
    bool keepsWorldMusic() const override { return m_keepsWorldMusic; }
    std::optional<SoundHandle> playCue(SoundPlayer& output, const ShopEvent& event) override;
    std::optional<SoundHandle> levelGained(SoundPlayer& output, const PartyMember& member,
                                           SoundHandle after) override;
    std::optional<SoundHandle> startTallyLoop(SoundPlayer& output) override;
    /** Also renders, as a seat is first seen, the line its level gained will say, so that
     * `levelGained` only plays it. */
    void update(SoundPlayer& output, const ShopSession& session, bool heard) override;
    void stop(SoundPlayer& output) override;
    void endVisit(SoundPlayer& output) override;
    /** How many of its sounds it has rendered, each once, since it was last stopped. */
    usize renders() const { return (m_sting ? 1 : 0) + m_words.size(); }

private:
    /** A seat's count: how many have ended, none before it is first seen counting, and the
     * effect of the one running. */
    struct Count {
        std::optional<s32> done;
        SoundHandle effect = kNoSound;
        /** A pressed it to its end, which stops the effect without a sting (e080c770's
         * FUN_e0814df8). */
        bool skipped = false;
    };
    /** `source` rendered whole, up to the longest line; null when empty. */
    static std::unique_ptr<SoundClip> render(const std::shared_ptr<StreamSource>& source);
    /** The level-up effect, rendered at its first ask; null when empty. */
    const SoundClip* sting();
    /** What `cue` says, rendered at its first ask; null when empty. */
    const SoundClip* words(const LegendsSpeechCue& cue);
    /** The phrase said of `member` reaching its level from `entryLevel`; none where the N64
     * has no name for it. */
    std::optional<LegendsSpeechCue> phrase(const PartyMember& member, s32 entryLevel) const;
    void startSong(SoundPlayer& output);

    LegendsSounds m_effects;
    LegendsSpeech m_speech;
    std::shared_ptr<StreamSource> m_song;
    SoundHandle m_songHandle = kNoSound;
    bool m_songPlayed = false;
    ShopVisit m_visit = ShopVisit::Level;
    bool m_keepsWorldMusic = false;
    std::array<Count, 4> m_counts;
    std::array<std::optional<s32>, 4> m_entryLevels;
    bool m_tallied = false; ///< every seat has left the tally
    bool m_closed = false;  ///< every seat is done
    /** Rendered once each, kept while they may play. */
    std::optional<std::unique_ptr<SoundClip>> m_sting;
    std::map<std::vector<u16>, std::unique_ptr<SoundClip>> m_words;
    std::vector<SoundHandle> m_started;
};

} // namespace gdl::game
