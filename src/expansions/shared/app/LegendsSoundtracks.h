#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/audio/StreamSource.h"

#include "expansions/shared/characters/LegendsProgress.h"
#include "game/audio/LevelSoundtracks.h"

namespace gdl::game {

/** The ids the settings name the Legends soundtracks by. A saved choice keeps its id, so these
 * never change. */
inline constexpr std::string_view kLegendsN64Soundtrack = "n64";
inline constexpr std::string_view kLegendsDreamcastSoundtrack = "dreamcast";
/** The text ids of those soundtracks' names on the Soundtrack settings page. */
inline constexpr std::string_view kLegendsN64SoundtrackLabel = "soundtrack.n64";
inline constexpr std::string_view kLegendsDreamcastSoundtrackLabel = "soundtrack.dreamcast";

/** Where the Legends campaigns' music is looked for, as legendsMaps looks for their maps: the
 * configured assets first, then the executable's folder and the working folder, each with its
 * ancestors. */
struct LegendsSoundtrackRoots {
    std::filesystem::path assetRoot;
    std::filesystem::path executableDirectory;
    std::filesystem::path workingDirectory;
};

/**
 * The Legends level that is Dark Legacy's `level` ("B3"), by its folder's name in the
 * platform's extraction; none where the Legends game has no such stage.
 *
 * The N64's: its castle, mountain, ice, town, battle, underworld and cathedral levels are Dark
 * Legacy's A, B, I, G, H, F and E realms in order (its critters' realm letters, LegendsCritters;
 * its bosses' counterparts, LegendsBosses), its sixth castle level the Dungeon (A6), its town's
 * fifth the Plague Fiend's (K5), its secret levels S2 to S6 and its tower the Tower. It has no
 * A2, H4 or G5, and nothing of the desert, forest, dream or sky realms.
 *
 * The Dreamcast's levels carry Dark Legacy's own codes. Its H4 is a second Trenches, not the
 * Citadel, and so stands for nothing.
 */
std::optional<std::string> legendsStageOf(LegendsPlatform platform, std::string_view level);

/** Dark Legacy's level that the platform's own `stage`, its folder's name, is: legendsStageOf
 * the other way; none for a stage Dark Legacy has no level of. */
std::optional<std::string> legendsLevelOf(LegendsPlatform platform, std::string_view stage);

/** The id of the platform's own soundtrack, which its worlds' choice of soundtrack is also
 * saved under (AudioConfig::soundtracks). */
std::string_view legendsSoundtrackOf(LegendsPlatform platform);

/** Both Legends soundtracks, N64 then Dreamcast, as they stand for `level`, or for no level in
 * particular when it is empty. One is installed while its campaign's maps are found and this
 * build can play its music; it has a track where the level has a Legends stage whose music is
 * found. Looked for afresh at each ask; one soundtrack's fault hides no other. */
std::vector<SoundtrackOffer> legendsSoundtracks(std::string_view level,
                                                const LegendsSoundtrackRoots& roots);

/** Both Legends soundtracks as they stand in the platform's own `stage`: its own has a track
 * where the stage's music is found, whether or not Dark Legacy has a level of the stage; the
 * other where Dark Legacy has, and it has a stage of that level whose music is found. */
std::vector<SoundtrackOffer> legendsStageSoundtracks(LegendsPlatform platform,
                                                     std::string_view stage,
                                                     const LegendsSoundtrackRoots& roots);

/** Both Legends soundtracks, N64 then Dreamcast, as they stand for Dark Legacy's main menu:
 * each installed as for the levels; the N64's has its main menu song wherever its music is
 * installed, the Dreamcast's where the stream of its Tower, which its main menu plays, is
 * found. Looked for afresh at each ask; one soundtrack's fault hides no other. */
std::vector<SoundtrackOffer> legendsTitleSoundtracks(const LegendsSoundtrackRoots& roots);

/** Both Legends soundtracks as Dark Legacy's Soundtrack page offers them: for `level`, the Dark
 * Legacy level in play, as legendsSoundtracks has them; with none, in the title's options, for
 * the main menu, as legendsTitleSoundtracks has them. */
std::vector<SoundtrackOffer> legendsSettingsSoundtracks(std::optional<std::string_view> level,
                                                        const LegendsSoundtrackRoots& roots);

/** Legends soundtrack `id`'s main menu music, ready to loop at the loudness Legends music is
 * given in its own levels: the N64's main menu song (kLegendsN64MenuSong), the Dreamcast's
 * Tower stream. Null when it has none, and, with one warning saying why, when music that should
 * open does not: Dark Legacy's is heard then. */
std::shared_ptr<StreamSource> openLegendsTitleSoundtrack(std::string_view id,
                                                         const LegendsSoundtrackRoots& roots);

/** What character selection plays for Legends soundtrack `id`: the Dreamcast's own selection
 * loop where its campaign is installed (openDreamcastSelectionMusic, under its maps' native
 * root), with one warning saying why, and that Dark Legacy's plays, when it will not open. The
 * N64's main menu song plays on there, as the N64 keeps song 16 through its select (state 10
 * starts and stops no song), so it has none of its own; nor has any other id. */
SelectionMusic openLegendsSelectionMusic(std::string_view id, const LegendsSoundtrackRoots& roots);

/** Legends soundtrack `id`'s track for Dark Legacy's `level`, ready to loop at the loudness
 * Legends music is given in its own levels; null when it has none, and, with one warning
 * saying why, when a track that should open does not: the level's own music is heard then. */
std::shared_ptr<StreamSource> openLegendsSoundtrack(std::string_view id, std::string_view level,
                                                    const LegendsSoundtrackRoots& roots);

} // namespace gdl::game
