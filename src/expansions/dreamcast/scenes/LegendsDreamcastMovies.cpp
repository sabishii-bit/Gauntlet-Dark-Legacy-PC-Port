#include "expansions/dreamcast/scenes/LegendsDreamcastMovies.h"

#include <array>
#include <exception>
#include <format>
#include <utility>

#include "engine/core/Log.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "expansions/dreamcast/audio/DreamcastSoundBank.h"

namespace gdl::game {

namespace {

constexpr s32 kUnderworldSkorne = 33;
constexpr std::array<std::string_view, 2> kEndingMovies{"ENDWIN", "GARM"};

} // namespace

bool legendsDreamcastEndsCampaign(s32 bossKind) {
    return bossKind == kUnderworldSkorne;
}

std::optional<MovieSource> legendsDreamcastMovie(const std::filesystem::path& nativeRoot,
                                                 std::string_view name) {
    const std::filesystem::path disc = nativeRoot.parent_path() / "disc";
    auto picture = AssetLocator{disc / "ZMOVIES"}.find(std::format("{}.M1V", name));
    if (!picture) {
        return std::nullopt;
    }
    MovieSource movie{std::move(*picture), {}};
    try {
        if (const auto bank = AssetLocator{disc / "AUDIO"}.find(std::format("{}.BNK", name))) {
            auto samples = decodeDreamcastSoundBank(readFile(*bank));
            movie.sound = std::move(samples.front().clip);
        }
    } catch (const std::exception& error) {
        log::warn("Dreamcast movie {} plays without its sound: {}", name, error.what());
    }
    return movie;
}

std::vector<MovieSource> legendsDreamcastEndingMovies(const std::filesystem::path& nativeRoot) {
    std::vector<MovieSource> movies;
    for (const std::string_view name : kEndingMovies) {
        if (auto movie = legendsDreamcastMovie(nativeRoot, name)) {
            movies.push_back(std::move(*movie));
        } else {
            log::warn("Dreamcast ending movie {} is not on the extracted disc", name);
        }
    }
    return movies;
}

} // namespace gdl::game
