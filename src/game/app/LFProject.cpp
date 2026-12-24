#include "game/app/LFProject.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/platform/Paths.h"
#include "game/config/LFJson.h"
#include "game/level/LevelCatalog.h"

namespace gdl::game {
namespace fs = std::filesystem;

bool LFProject::requested(std::span<const std::string_view> args) {
    return std::ranges::any_of(args, [](auto arg) { return arg.starts_with("--pc-"); });
}

int LFProject::capabilities(const char* version) {
    auto capabilities = nlohmann::json::array();
#if defined(_WIN32) || defined(__linux__)
    capabilities = {"core-01-r2", "gameplay-01-r1", "hub-01-r1", "media-01-r1", "native-01-r1",
                    "pc-package-v1", "routes-01-r1", "stock-routes-01-r1"};
#endif
    const nlohmann::json answer{{"protocol", "gdl-pc"},
                                {"protocolVersion", 1},
                                {"runtimeVersion", version},
                                {"manifestSchemaVersions", {2}},
                                {"capabilities", std::move(capabilities)}};
    return std::puts(answer.dump().c_str()) < 0 ? 1 : 0;
}

std::string LFProject::prepare(std::span<const std::string_view> args, const fs::path& bin) {
    constexpr auto kUsage = "Use --pc-package <absolute .lfmod> --pc-campaign <campaign ID> "
                           "with optional --assets <absolute Gauntlet folder>";
    if (args.size() != 4 && args.size() != 6) {
        return kUsage;
    }
    fs::path package;
    std::string_view campaign;
    for (usize i = 0; i < args.size(); i += 2) {
        const auto value = args[i + 1];
        if (value.empty()) {
            return kUsage;
        }
        if (args[i] == "--pc-package" && package.empty()) {
            package = paths::fromUtf8(value);
        } else if (args[i] == "--pc-campaign" && campaign.empty()) {
            campaign = value;
        } else if (args[i] == "--assets" && m_stock.empty()) {
            m_stock = paths::fromUtf8(value);
        } else {
            return kUsage;
        }
    }
    if (!package.is_absolute() || !lf::validId(campaign)) {
        return kUsage;
    }
    if (m_stock.empty()) {
        m_stock = bin / "Gauntlet";
    }
    try {
        if (!LFInstall::directory(m_stock)) {
            return "Choose an installed game with local revision 1 Gauntlet data";
        }
#ifdef _WIN32
        const auto* const decoder = "lfdecode.exe";
#else
        const auto* const decoder = "lfdecode";
#endif
        if (!LFInstall::regular(bin / decoder)) {
            return std::string("Restore ") + decoder + " beside the game";
        }
        LevelCatalog levels;
        if (!levels.load(m_stock)) {
            return "Restore the original level catalog in the Gauntlet folder";
        }
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto scratch = fs::temp_directory_path() / ("gdl-project-" + std::to_string(stamp));
        if (!LFInstall::directory(scratch.parent_path()) || !LFInstall::makePrivate(scratch)) {
            return "Choose a writable local temporary folder";
        }
        m_private = scratch;
        LFInstall store(m_private / "Campaigns", m_stock, levels);
        const auto input = store.review({package, {}, false});
        if (!input) {
            return input.error();
        }
        if (input->manifest.campaignId != campaign) {
            return "Selected project and package campaign IDs do not match";
        }
        if (!input->issue.empty()) {
            return input->issue;
        }
        if (const auto error = store.install(*input); !error.empty()) {
            return error;
        }
        const auto& id = input->manifest.packageId;
        const auto copy = m_private / "Campaigns" / "Installed" / id / "source.lfmod";
        const auto installed = store.review({copy, id, true});
        if (!installed || installed->digest != input->digest) {
            return "Private test copy changed. Export and try again";
        }
        auto session = store.play(*installed);
        if (!session) {
            return session.error();
        }
        m_active = std::move(*session);
        return {};
    } catch (const fs::filesystem_error&) {
        return "Check permissions and available space for the package and temporary folder";
    }
}

std::unique_ptr<LFSession> LFProject::takeSession() {
    return std::move(m_active);
}

LFProject::~LFProject() {
    m_active.reset();
    if (!m_private.empty()) {
        std::error_code error;
        fs::remove_all(m_private, error);
        if (error) {
            std::fputs("Play Project could not remove its temporary files\n", stderr);
        }
    }
}

}
