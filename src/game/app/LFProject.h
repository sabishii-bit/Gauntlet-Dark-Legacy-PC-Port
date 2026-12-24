#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "game/level/LFInstall.h"

namespace gdl::game {

/** Play Project owns its private library until the game and its selected session have closed. */
class LFProject {
public:
    LFProject() = default;
    LFProject(const LFProject&) = delete;
    LFProject& operator=(const LFProject&) = delete;
    ~LFProject();

    static bool requested(std::span<const std::string_view> args);
    static int capabilities(const char* version);
    std::string prepare(std::span<const std::string_view> args,
                        const std::filesystem::path& bin);
    const std::filesystem::path& stock() const { return m_stock; }
    std::filesystem::path saves() const { return m_private / "saves"; }
    std::unique_ptr<LFSession> takeSession();

private:
    std::filesystem::path m_stock;
    std::filesystem::path m_private;
    std::unique_ptr<LFSession> m_active;
};

}
