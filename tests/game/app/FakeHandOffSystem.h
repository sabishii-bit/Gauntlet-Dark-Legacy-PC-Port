#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Expected.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"
#include "engine/platform/Process.h"

#include "TestSupport.h"
#include "game/app/LauncherHandOff.h"

namespace gdl::test {

inline constexpr u32 kGameId = 4242;
inline constexpr u32 kLauncherId = 777;
inline constexpr std::string_view kFreshWindowsSettings =
    "[launcher]\n"
    "schema = 1\n"
    "minLauncher = 1.0.0-beta\n"
    "program = GauntletDarkLegacy-Launcher.exe\n"
    "\n"
    "[updates]\n"
    "automatic = true\n";

class FakeHandOffSystem final : public game::HandOffSystem {
public:
    explicit FakeHandOffSystem(std::filesystem::path folder) : m_folder(std::move(folder)) {
        plainFiles.insert(m_folder / game::kWindowsLauncherName);
    }
    ~FakeHandOffSystem() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(FakeHandOffSystem);

    game::HandOffPlatform platform() const override { return hostPlatform; }
    std::filesystem::path executableDirectory() const override {
        ++folderReads;
        return m_folder;
    }
    std::string variable(std::string_view name) const override {
        ++variableReads;
        return name == game::kStartedByLauncherVariable ? marker : std::string{};
    }
    bool isPlainFile(const std::filesystem::path& path) const override {
        return plainFiles.contains(path);
    }
    Expected<u32, std::string> start(const process::DetachedProgram& program) override {
        started.push_back(program);
        if (refusal.has_value()) {
            return Unexpected{*refusal};
        }
        return kLauncherId;
    }
    bool startedEndedWithin(std::chrono::milliseconds wait) override {
        waits.push_back(wait);
        return launcherEnds;
    }
    void allowStartedForeground() override { foregroundAfterWaits.push_back(waits.size()); }
    u32 processId() const override { return kGameId; }

    game::HandOffPlatform hostPlatform = game::HandOffPlatform::Windows;
    std::string marker;
    std::set<std::filesystem::path> plainFiles;
    std::optional<std::string> refusal;
    bool launcherEnds = false;
    std::vector<process::DetachedProgram> started;
    std::vector<std::chrono::milliseconds> waits;
    std::vector<usize> foregroundAfterWaits;
    mutable usize folderReads = 0;
    mutable usize variableReads = 0;

private:
    std::filesystem::path m_folder;
};

inline std::filesystem::path installed(std::string_view name,
                                       std::optional<std::string_view> settings) {
    const auto folder = scratchDirectory(name);
    if (settings.has_value()) {
        const auto path = folder / paths::fromUtf8(game::kLaunchSettingsPath);
        std::filesystem::create_directories(path.parent_path());
        writeTextFile(path, *settings);
    }
    return folder;
}

} // namespace gdl::test
