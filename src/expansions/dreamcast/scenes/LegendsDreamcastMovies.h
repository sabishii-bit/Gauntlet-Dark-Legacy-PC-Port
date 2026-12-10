#pragma once

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/scenes/MovieScene.h"

namespace gdl::game {

/** Whether the fall of the boss of native kind `bossKind` wins the Dreamcast campaign: the
 * Underworld's Skorne and no other (the test at 8c09dbb0 before FUN_8c070d20). */
bool legendsDreamcastEndsCampaign(s32 bossKind);

/** One of the disc's movies by its name: the picture under ZMOVIES and, for its sound, the
 * one sample of the bank of that name under AUDIO, which the original starts once as the
 * picture starts and never lines up with it again (FUN_8c063860). Nothing when the disc
 * holds no such picture; silent when it holds no such bank. `nativeRoot` is the folder of
 * the extraction's native files, beside the disc's. */
std::optional<MovieSource> legendsDreamcastMovie(const std::filesystem::path& nativeRoot,
                                                 std::string_view name);

/** The movies the campaign ends with, played between Sumner's last words and the shop and
 * not ended by a button: the jester's fall (ENDWIN, movie 28 of FUN_8c070d20). The original
 * follows it with Garm in the Underworld (GARM, movie 29 of FUN_8c070d80), which the port
 * leaves out by choice. Empty when the disc lacks the picture. */
std::vector<MovieSource> legendsDreamcastEndingMovies(const std::filesystem::path& nativeRoot);

} // namespace gdl::game
