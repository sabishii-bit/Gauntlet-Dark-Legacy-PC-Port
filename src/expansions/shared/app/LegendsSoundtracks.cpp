#include "expansions/shared/app/LegendsSoundtracks.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <exception>
#include <format>
#include <map>
#include <system_error>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "expansions/dreamcast/audio/DreamcastStream.h"
#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "expansions/dreamcast/scenes/LegendsMusic.h"
#include "expansions/n64/audio/LegendsAudioMix.h"
#include "expansions/n64/audio/N64LegendsStream.h"
#include "expansions/n64/scenes/LegendsN64Music.h"
#include "expansions/shared/scenes/LegendsMapCatalog.h"

namespace gdl::game {

namespace {

/** Dark Legacy's level and the N64 level that is the same stage. */
struct N64Stage {
    std::string_view level;
    std::string_view folder;
};
constexpr std::array<N64Stage, 34> kN64Stages{{
    {"A1", "castle1"}, {"A6", "castle6"}, {"A3", "castle3"}, {"A4", "castle4"}, {"A5", "castle5"},
    {"B1", "mount1"},  {"B2", "mount2"},  {"B3", "mount3"},  {"B4", "mount4"},  {"B5", "mount5"},
    {"B6", "mount6"},  {"I1", "ice1"},    {"I2", "ice2"},    {"I3", "ice3"},    {"I4", "ice4"},
    {"I5", "ice5"},    {"G1", "town1"},   {"G2", "town2"},   {"G3", "town3"},   {"G4", "town4"},
    {"K5", "town5"},   {"H1", "battle1"}, {"H2", "battle2"}, {"H3", "battle3"}, {"F1", "hell1"},
    {"F2", "hell2"},   {"E1", "boss1"},   {"E2", "boss2"},   {"S2", "secret2"}, {"S3", "secret3"},
    {"S4", "secret4"}, {"S5", "secret5"}, {"S6", "secret6"}, {"L1", "tower2"},
}};

/** Dark Legacy's tower, and the Dreamcast's by its own code. */
constexpr std::string_view kTowerLevel = "L1";
constexpr std::string_view kDreamcastTower = "levelt1";
/** The Dreamcast stage whose stream its main menu plays: 1ST_READ.BIN's main menu (FUN_8c09c960,
 * 8c09c9b0) starts the stream "tower" by name, the one tower.wad's LEVL t1 names in AUDS 0. */
constexpr std::string_view kDreamcastMenuStage = kDreamcastTower;
constexpr std::string_view kDreamcastLevelPrefix = "level";
/** The Dreamcast levels whose codes are Dark Legacy's but whose stages are not. */
constexpr std::array<std::string_view, 1> kDreamcastOthers{"H4"};

/** The bank the N64's songs cannot be sequenced without, under its extraction's audio folder. */
constexpr std::string_view kN64AudioFolder = "audio";
[[maybe_unused]] constexpr std::array<std::string_view, 4> kN64Bank{
    "gauntlet.proj", "gauntlet.pool", "gauntlet.sdir", "gauntlet.samp"};

struct Soundtrack {
    std::string_view id;
    std::string_view label;
    LegendsPlatform platform;
};
constexpr std::array<Soundtrack, 2> kSoundtracks{{
    {kLegendsN64Soundtrack, kLegendsN64SoundtrackLabel, LegendsPlatform::N64},
    {kLegendsDreamcastSoundtrack, kLegendsDreamcastSoundtrackLabel, LegendsPlatform::Dreamcast},
}};

const Soundtrack* soundtrackOf(std::string_view id) {
    for (const Soundtrack& soundtrack : kSoundtracks) {
        if (soundtrack.id == id) {
            return &soundtrack;
        }
    }
    return nullptr;
}

/** The platform's maps as they are installed here; none without its extraction. */
std::vector<LegendsMapEntry> mapsOf(LegendsPlatform platform, const LegendsSoundtrackRoots& roots) {
    return legendsMaps(platform, roots.assetRoot, roots.executableDirectory,
                       roots.workingDirectory);
}

/** The folder that holds the platform's level folders, from any map found in it. */
std::filesystem::path levelsFolder(const std::vector<LegendsMapEntry>& maps) {
    return maps.front().directory.parent_path();
}

/** Whether this build sequences the N64's songs and its bank's files are all here. Their
 * contents are judged when a song is opened. */
bool n64MusicFound([[maybe_unused]] const std::filesystem::path& levels) {
#if GDL_LEGENDS_AUDIO
    const std::filesystem::path audio = levels.parent_path() / kN64AudioFolder;
    return std::ranges::all_of(kN64Bank, [&](std::string_view file) {
        std::error_code error;
        return std::filesystem::is_regular_file(audio / file, error);
    });
#else
    // A build without the sequencer plays none of it, whatever is installed.
    return false;
#endif
}

/** The Dreamcast stream the stage's own records name, when that file is here. */
std::optional<std::filesystem::path> dreamcastTrack(const std::filesystem::path& levels,
                                                    std::string_view stage) {
    auto track = dreamcastLegendsMusic(levels / stage);
    std::error_code error;
    if (track && !std::filesystem::is_regular_file(*track, error)) {
        track.reset();
    }
    return track;
}

/** Whether the installed soundtrack has a track for its own `stage`. */
bool hasTrack(const Soundtrack& soundtrack, std::string_view stage,
              const std::filesystem::path& levels) {
    if (soundtrack.platform == LegendsPlatform::N64) {
        return legendsN64SongForLevel(stage).has_value();
    }
    return dreamcastTrack(levels, stage).has_value();
}

/** The soundtrack as it stands for its own `stage`: none has no track, and `anywhere` asks of
 * no stage in particular. */
SoundtrackOffer offerOf(const Soundtrack& soundtrack, const std::optional<std::string>& stage,
                        bool anywhere, const LegendsSoundtrackRoots& roots) {
    SoundtrackOffer offer{.id = std::string(soundtrack.id), .label = std::string(soundtrack.label)};
    try {
        const auto maps = mapsOf(soundtrack.platform, roots);
        if (maps.empty()) {
            return offer;
        }
        const std::filesystem::path levels = levelsFolder(maps);
        offer.installed = soundtrack.platform != LegendsPlatform::N64 || n64MusicFound(levels);
        offer.hasTrack =
            offer.installed && (anywhere || (stage && hasTrack(soundtrack, *stage, levels)));
    } catch (const std::exception& error) {
        log::warn("Soundtrack: the {} soundtrack could not be looked for: {}", soundtrack.id,
                  error.what());
        offer.installed = false;
        offer.hasTrack = false;
    }
    return offer;
}

/** The N64 song at the loudness its own levels give it. A song's measure is taken once: it is
 * the song's own, whichever level asks for it. */
std::shared_ptr<StreamSource> n64Track(const std::filesystem::path& levels, u16 song) {
    auto stream = std::make_shared<N64LegendsStream>();
    if (!stream->open(levels.parent_path() / kN64AudioFolder, song)) {
        return nullptr;
    }
    static std::map<u16, legends_audio_mix::Calibration> measured;
    auto known = measured.find(song);
    if (known == measured.end()) {
        const auto measure =
            legends_audio_mix::calibrate(*stream, legends_audio_mix::Source::Music);
        if (!measure) {
            return nullptr;
        }
        known = measured.emplace(song, *measure).first;
    }
    return legends_audio_mix::prepare(std::move(stream), legends_audio_mix::Source::Music,
                                      known->second);
}

/** The soundtrack's main menu music as it stands: the N64's is a song of its bank, there
 * wherever its music is; the Dreamcast's is its menu stage's stream. */
SoundtrackOffer titleOfferOf(const Soundtrack& soundtrack, const LegendsSoundtrackRoots& roots) {
    if (soundtrack.platform == LegendsPlatform::N64) {
        return offerOf(soundtrack, std::nullopt, true, roots);
    }
    return offerOf(soundtrack, std::string(kDreamcastMenuStage), false, roots);
}

/** The soundtrack's track in its installed campaign: the N64's `song`, or the Dreamcast
 * `stage`'s stream. Null without a word where its platform has none to expect; null with one
 * warning, naming `what` was opened and what is heard `instead`, when one that should open
 * does not. */
std::shared_ptr<StreamSource> openInstalled(const Soundtrack& soundtrack, std::optional<u16> song,
                                            std::string_view stage,
                                            const LegendsSoundtrackRoots& roots,
                                            std::string_view what, std::string_view instead) {
    std::string cause = "its music is not installed";
    try {
        const auto maps = mapsOf(soundtrack.platform, roots);
        if (!maps.empty()) {
            const std::filesystem::path levels = levelsFolder(maps);
            if (soundtrack.platform == LegendsPlatform::N64) {
                if (!song) {
                    return nullptr;
                }
                if (auto track = n64Track(levels, *song)) {
                    return track;
                }
                cause = "its song needs the complete, unchanged US audio bank and a build that "
                        "plays it";
            } else {
                const auto file = dreamcastTrack(levels, stage);
                if (!file) {
                    return nullptr;
                }
                auto stream = std::make_shared<DreamcastStream>();
                if (stream->open(*file)) {
                    return stream;
                }
                cause = "its stream could not be read";
            }
        }
    } catch (const std::exception& error) {
        cause = error.what();
    }
    log::warn("Soundtrack: the {} {} could not be opened ({}); playing {}", soundtrack.id, what,
              cause, instead);
    return nullptr;
}

} // namespace

std::optional<std::string> legendsStageOf(LegendsPlatform platform, std::string_view level) {
    if (platform == LegendsPlatform::N64) {
        for (const N64Stage& stage : kN64Stages) {
            if (stage.level == level) {
                return std::string(stage.folder);
            }
        }
        return std::nullopt;
    }
    if (level == kTowerLevel) {
        return std::string(kDreamcastTower);
    }
    // A realm's letter and a level's digit, as Dark Legacy's catalogue writes them.
    if (level.size() != 2 || std::isupper(static_cast<unsigned char>(level[0])) == 0 ||
        std::isdigit(static_cast<unsigned char>(level[1])) == 0 ||
        std::ranges::find(kDreamcastOthers, level) != kDreamcastOthers.end()) {
        return std::nullopt;
    }
    std::string stage(kDreamcastLevelPrefix);
    stage += static_cast<char>(std::tolower(static_cast<unsigned char>(level[0])));
    stage += level[1];
    return stage;
}

std::vector<SoundtrackOffer> legendsSoundtracks(std::string_view level,
                                                const LegendsSoundtrackRoots& roots) {
    std::vector<SoundtrackOffer> offers;
    offers.reserve(kSoundtracks.size());
    for (const Soundtrack& soundtrack : kSoundtracks) {
        offers.push_back(
            offerOf(soundtrack, legendsStageOf(soundtrack.platform, level), level.empty(), roots));
    }
    return offers;
}

std::optional<std::string> legendsLevelOf(LegendsPlatform platform, std::string_view stage) {
    if (platform == LegendsPlatform::N64) {
        for (const N64Stage& known : kN64Stages) {
            if (known.folder == stage) {
                return std::string(known.level);
            }
        }
        return std::nullopt;
    }
    // The Dreamcast's stages carry Dark Legacy's codes: the one this stage would be, when it
    // is that level's stage in turn.
    std::string level{kTowerLevel};
    if (stage != kDreamcastTower) {
        if (stage.size() != kDreamcastLevelPrefix.size() + 2 ||
            !stage.starts_with(kDreamcastLevelPrefix)) {
            return std::nullopt;
        }
        level.clear();
        level += static_cast<char>(
            std::toupper(static_cast<unsigned char>(stage[kDreamcastLevelPrefix.size()])));
        level += stage.back();
    }
    return legendsStageOf(platform, level) == stage ? std::optional{level} : std::nullopt;
}

std::string_view legendsSoundtrackOf(LegendsPlatform platform) {
    return platform == LegendsPlatform::N64 ? kLegendsN64Soundtrack : kLegendsDreamcastSoundtrack;
}

std::vector<SoundtrackOffer> legendsStageSoundtracks(LegendsPlatform platform,
                                                     std::string_view stage,
                                                     const LegendsSoundtrackRoots& roots) {
    const std::optional<std::string> level = legendsLevelOf(platform, stage);
    std::vector<SoundtrackOffer> offers;
    offers.reserve(kSoundtracks.size());
    for (const Soundtrack& soundtrack : kSoundtracks) {
        // Its own world's stage is asked of directly: Dark Legacy need have no level of it.
        std::optional<std::string> asked;
        if (soundtrack.platform == platform) {
            asked = std::string(stage);
        } else if (level) {
            asked = legendsStageOf(soundtrack.platform, *level);
        }
        offers.push_back(offerOf(soundtrack, asked, false, roots));
    }
    return offers;
}

std::vector<SoundtrackOffer> legendsTitleSoundtracks(const LegendsSoundtrackRoots& roots) {
    std::vector<SoundtrackOffer> offers;
    offers.reserve(kSoundtracks.size());
    for (const Soundtrack& soundtrack : kSoundtracks) {
        offers.push_back(titleOfferOf(soundtrack, roots));
    }
    return offers;
}

std::vector<SoundtrackOffer> legendsSettingsSoundtracks(std::optional<std::string_view> level,
                                                        const LegendsSoundtrackRoots& roots) {
    return level ? legendsSoundtracks(*level, roots) : legendsTitleSoundtracks(roots);
}

std::shared_ptr<StreamSource> openLegendsTitleSoundtrack(std::string_view id,
                                                         const LegendsSoundtrackRoots& roots) {
    const Soundtrack* soundtrack = soundtrackOf(id);
    if (soundtrack == nullptr) {
        return nullptr; // no such soundtrack: nothing was expected
    }
    return openInstalled(*soundtrack, kLegendsN64MenuSong, kDreamcastMenuStage, roots,
                         "main menu music", "Dark Legacy's");
}

SelectionMusic openLegendsSelectionMusic(std::string_view id, const LegendsSoundtrackRoots& roots) {
    const Soundtrack* soundtrack = soundtrackOf(id);
    if (soundtrack == nullptr || soundtrack->platform != LegendsPlatform::Dreamcast) {
        return {}; // its main menu music plays on, or nothing of its own was expected
    }
    std::string cause = "its sound bank could not be read";
    try {
        const auto maps = mapsOf(soundtrack->platform, roots);
        if (maps.empty()) {
            return {};
        }
        // The select setup plays its bank's loop (FUN_8c0d1840 -> FUN_8c0dcd20(1)).
        if (auto track = openDreamcastSelectionMusic(levelsFolder(maps).parent_path())) {
            return {.own = true, .track = std::move(track)};
        }
    } catch (const std::exception& error) {
        cause = error.what();
    }
    log::warn("Soundtrack: the {} character selection music could not be opened ({}); playing "
              "Dark Legacy's",
              soundtrack->id, cause);
    return {.own = true};
}

std::shared_ptr<StreamSource> openLegendsSoundtrack(std::string_view id, std::string_view level,
                                                    const LegendsSoundtrackRoots& roots) {
    const Soundtrack* soundtrack = soundtrackOf(id);
    const auto stage = soundtrack != nullptr ? legendsStageOf(soundtrack->platform, level)
                                             : std::optional<std::string>{};
    if (!stage) {
        return nullptr; // no such soundtrack, or no such stage in it: nothing was expected
    }
    const auto song = soundtrack->platform == LegendsPlatform::N64 ? legendsN64SongForLevel(*stage)
                                                                   : std::optional<u16>{};
    return openInstalled(*soundtrack, song, *stage, roots, std::format("track for {}", level),
                         "the level's own");
}

} // namespace gdl::game
