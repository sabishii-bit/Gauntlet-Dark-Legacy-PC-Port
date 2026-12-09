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

/** Both Legends soundtracks, N64 then Dreamcast, as they stand for `level`, or for no level in
 * particular when it is empty. One is installed while its campaign's maps are found and this
 * build can play its music; it has a track where the level has a Legends stage whose music is
 * found. Looked for afresh at each ask; one soundtrack's fault hides no other. */
std::vector<SoundtrackOffer> legendsSoundtracks(std::string_view level,
                                                const LegendsSoundtrackRoots& roots);

/** Legends soundtrack `id`'s track for Dark Legacy's `level`, ready to loop at the loudness
 * Legends music is given in its own levels; null when it has none, and, with one warning
 * saying why, when a track that should open does not. */
std::shared_ptr<StreamSource> openLegendsSoundtrack(std::string_view id, std::string_view level,
                                                    const LegendsSoundtrackRoots& roots);

} // namespace gdl::game
