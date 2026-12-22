#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/platform/Paths.h"

#include "expansions/dreamcast/audio/DreamcastStream.h"
#include "expansions/dreamcast/scenes/LegendsMusic.h"
#include "expansions/n64/audio/LegendsAudioMix.h"
#include "expansions/n64/audio/N64LegendsStream.h"
#include "expansions/n64/scenes/LegendsN64Music.h"
#include "expansions/shared/app/LegendsSoundtracks.h"
#include "expansions/shared/app/LegendsWorldMusic.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "game/app/Gauntlet.h"
#include "game/app/OnlineRun.h"
#include "game/audio/LevelSoundtracks.h"
#include "game/console/DevConsole.h"
#include "game/level/LevelMusic.h"
#include "game/level/LevelWorld.h"

namespace gdl::game {
namespace {
/** Where the soundtracks' music is looked for: from the game's own data, as the HUD looks' art
 * is. */
LegendsSoundtrackRoots soundtrackRoots(const std::filesystem::path& assetRoot) {
    std::error_code error;
    auto working = std::filesystem::current_path(error); // none when it cannot be read
    return {.assetRoot = assetRoot,
            .executableDirectory = paths::executableDirectory(),
            .workingDirectory = std::move(working)};
}

/** A Legends level's folder, whether or not its path ends in a separator. */
std::filesystem::path stageFolder(const std::filesystem::path& levelDirectory) {
    auto directory = levelDirectory.lexically_normal();
    return directory.filename().empty() ? directory.parent_path() : directory;
}

/** A Legends stage's own music, with what the console calls it; none, with the console told
 * why, when it has none or it will not open. */
std::shared_ptr<StreamSource> openStageMusic(const std::filesystem::path& directory,
                                             LegendsPlatform platform, DevConsole& console,
                                             std::string& name, std::optional<u16> override) {
    if (platform == LegendsPlatform::N64) {
        const auto song =
            override ? override : legendsN64SongForLevel(paths::utf8(directory.filename()));
        if (!song) {
            console.print("No native soundtrack binding was found for this N64 directory.");
            return nullptr;
        }
        auto stream = std::make_shared<N64LegendsStream>();
        if (!stream->open(directory.parent_path().parent_path() / "audio", *song)) {
            console.print("Native N64 music requires the complete, unchanged US audio bank.");
            return nullptr;
        }
        name = std::format("N64 song {}", *song);
        return legends_audio_mix::prepare(std::move(stream), legends_audio_mix::Source::Music);
    }
    const auto music = dreamcastLegendsMusic(directory);
    if (!music) {
        console.print("No verified native soundtrack binding was found for this directory.");
        return nullptr;
    }
    auto stream = std::make_shared<DreamcastStream>();
    if (!stream->open(*music)) {
        console.print("The level's native music stream could not be opened.");
        return nullptr;
    }
    name = paths::utf8(music->filename());
    return stream;
}
} // namespace

std::vector<SoundtrackOffer> Gauntlet::SoundtrackRouting::offers(std::string_view level) {
    return legendsSoundtracks(level, soundtrackRoots(m_game.m_options.unpackedDirectory));
}

std::shared_ptr<StreamSource> Gauntlet::SoundtrackRouting::open(std::string_view id,
                                                                std::string_view level) {
    return openLegendsSoundtrack(id, level, soundtrackRoots(m_game.m_options.unpackedDirectory));
}

std::vector<SoundtrackOffer> Gauntlet::SoundtrackRouting::titleOffers() {
    return legendsTitleSoundtracks(soundtrackRoots(m_game.m_options.unpackedDirectory));
}

std::shared_ptr<StreamSource> Gauntlet::SoundtrackRouting::openTitle(std::string_view id) {
    return openLegendsTitleSoundtrack(id, soundtrackRoots(m_game.m_options.unpackedDirectory));
}

SelectionMusic Gauntlet::SoundtrackRouting::openSelection(std::string_view id) {
    return openLegendsSelectionMusic(id, soundtrackRoots(m_game.m_options.unpackedDirectory));
}

SoundtrackChoices Gauntlet::SettingsRouting::soundtracks() {
    const std::filesystem::path& assetRoot = m_game.m_options.unpackedDirectory;
    const LegendsSoundtrackRoots roots = soundtrackRoots(assetRoot);
    SoundtrackChoices choices{.game = std::string(kDarkLegacySoundtrack), .offers = {}};
    SoundtrackOffer darkLegacy{.id = std::string(kDarkLegacySoundtrack),
                               .label = std::string(kDarkLegacySoundtrackLabel),
                               .installed = true,
                               .hasTrack = true};
    std::vector<SoundtrackOffer> others;
    const bool playing = m_game.m_play->scene.isOpen();
    const ImportedLevel* imported = playing ? m_game.m_play->world.imported() : nullptr;
    if (const auto* native = dynamic_cast<const LegendsLevel*>(imported)) {
        // A Legends world chooses for its own game, whose music it plays until told otherwise.
        // Dark Legacy's is heard there where the stage is a level of Dark Legacy's with music.
        const std::string stage = paths::utf8(stageFolder(native->directory()).filename());
        choices.game = legendsSoundtrackOf(native->platform());
        const auto level = legendsLevelOf(native->platform(), stage);
        darkLegacy.hasTrack = level && levelMusicFound(assetRoot, m_game.m_levels, *level);
        others = legendsStageSoundtracks(native->platform(), stage, roots);
    } else if (imported != nullptr) {
        // Any other level an expansion brought has its own music, and no soundtrack a track
        // for it.
        others = legendsSoundtracks({}, roots);
        for (SoundtrackOffer& offer : others) {
            offer.hasTrack = false;
        }
    } else {
        // Dark Legacy's level in play, offline or online (an online game's stages are all Dark
        // Legacy's own), or none in the title's options or between online stages, where a
        // soundtrack is heard where its main menu music is found.
        std::optional<std::string_view> level;
        if (playing) {
            level = m_game.m_play->world.ref().name;
        } else if (const LevelWorld* online =
                       m_game.m_online ? m_game.m_online->consoleWorld() : nullptr) {
            level = online->ref().name;
        }
        others = legendsSettingsSoundtracks(level, roots);
    }
    choices.offers.reserve(others.size() + 1);
    choices.offers.push_back(std::move(darkLegacy));
    for (SoundtrackOffer& offer : others) {
        choices.offers.push_back(std::move(offer));
    }
    return choices;
}

void Gauntlet::startLegendsMusic(const std::filesystem::path& levelDirectory,
                                 LegendsPlatform platform, DevConsole& console,
                                 std::optional<u16> song) {
    if (m_legendsSounds) {
        m_legendsSounds->stopAll();
        m_legendsSounds.reset();
    }
    m_legendsMusic.clear();
    try {
        const std::filesystem::path directory = stageFolder(levelDirectory);
        std::string ownName;
        std::shared_ptr<StreamSource> own =
            openStageMusic(directory, platform, console, ownName, song);
        if (!own) {
            return;
        }
        const std::string_view game = legendsSoundtrackOf(platform);
        std::vector<LegendsWorldMusic::Track> tracks;
        tracks.push_back({.id = std::string(game), .stream = std::move(own), .volume = 1.0f});
        // Beside it, what the other soundtracks play for the stage, where it is a level of
        // Dark Legacy's: they set out with the stage's own, whichever is heard.
        const std::string stage = paths::utf8(directory.filename());
        if (const auto level = legendsLevelOf(platform, stage)) {
            const std::filesystem::path& assetRoot = m_options.unpackedDirectory;
            if (auto music = openLevelMusic(assetRoot, m_levels, *level)) {
                tracks.push_back({.id = std::string(kDarkLegacySoundtrack),
                                  .stream = std::move(music->track),
                                  .volume = music->volume});
            }
            const LegendsSoundtrackRoots roots = soundtrackRoots(assetRoot);
            for (SoundtrackOffer& offer : legendsStageSoundtracks(platform, stage, roots)) {
                if (offer.id == game || !offer.usable()) {
                    continue;
                }
                if (auto track = openLegendsSoundtrack(offer.id, *level, roots)) {
                    tracks.push_back(
                        {.id = std::move(offer.id), .stream = std::move(track), .volume = 1.0f});
                }
            }
        }
        auto sounds = std::make_unique<SoundPlayer>(m_audio->mixer());
        sounds->setMasterVolume(m_config.audio.masterVolume);
        sounds->setCategoryVolume(SoundCategory::Music, m_config.audio.musicVolume);
        if (!m_legendsMusic.start(*sounds, std::move(tracks))) {
            return;
        }
        m_legendsMusic.choose(*sounds, m_config.audio.soundtrackFor(game));
        m_legendsSounds = std::move(sounds);
        console.print(std::format("Native soundtrack: {}", ownName));
    } catch (const std::exception& error) {
        m_legendsMusic.clear();
        console.print(std::format("Music could not start: {}", error.what()));
    }
}

void Gauntlet::updateOnlineSoundtrack() {
    const auto* world = m_online && m_online->playing() ? m_online->consoleWorld() : nullptr;
    const auto* stage = world ? dynamic_cast<const LegendsLevel*>(world->imported()) : nullptr;
    if (!stage) {
        if (!m_onlineTrack.empty()) {
            if (m_legendsSounds) {
                m_legendsSounds->stopAll();
                m_legendsSounds.reset();
            }
            m_legendsMusic.clear();
            m_onlineTrack.clear();
        }
        return;
    }
    if (m_onlineTrack != stage->directory()) {
        m_onlineTrack = stage->directory();
        startLegendsMusic(m_onlineTrack, stage->platform(), m_console);
    }
    if (m_legendsSounds) {
        m_legendsSounds->setMasterVolume(m_config.audio.masterVolume);
        m_legendsSounds->setCategoryVolume(SoundCategory::Music, m_config.audio.musicVolume);
        followLegendsSoundtrack();
        m_legendsSounds->update();
    }
}

void Gauntlet::followLegendsSoundtrack() {
    if (m_legendsSounds && m_legendsMusic.playing()) {
        m_legendsMusic.choose(*m_legendsSounds,
                              m_config.audio.soundtrackFor(m_legendsMusic.game()));
    }
}

} // namespace gdl::game
