#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

#include "engine/app/Application.h"
#include "engine/core/Types.h"

namespace gdl::game {

enum class CommandLineAction : u8 { Run, ShowHelp, ShowVersion, Fail };

class LFProject;

struct GameOptions {
    std::string playMovie; ///< play this VQ movie (name without extension) and quit
    std::filesystem::path unpackedDirectory; ///< retail tree, or an explicit legacy export
    std::filesystem::path dataDirectory;     ///< shipped configuration and text (the data/ tree)
    bool startAtTitle = false;               ///< skip the intro movies and open the title screen
    bool startAtDemo = false;                ///< open a level flyby without waiting at the title
    bool previewScreensaver = false;         ///< show the idle weapons and quit on input
    std::filesystem::path scenario;          ///< a described start to open straight into
    std::string netplayTest; ///< local or internet transport for the playable test harness
    std::string netplayRoom; ///< empty hosts; otherwise private invitation file to join
    std::filesystem::path netplayInvite; ///< host writes its private invitation here
    std::string netplayContent;          ///< launcher's SHA-256 of the native asset tree
    bool netplayAutoStart = false; ///< paired-window harness: start when both machines are ready
    bool netplayDropIn = false;
    LFProject* project = nullptr; ///< private session owned by the editor launch entry point
};

struct CommandLineResult {
    CommandLineAction action = CommandLineAction::Run;
    ApplicationDesc desc;
    GameOptions options;
    std::string message; ///< error text when action is Fail
};

/** Applies the process arguments (without argv[0]) on top of `defaults`. */
CommandLineResult parseCommandLine(std::span<const std::string_view> args, ApplicationDesc defaults,
                                   GameOptions defaultOptions = {});

const char* usageText();

} // namespace gdl::game
