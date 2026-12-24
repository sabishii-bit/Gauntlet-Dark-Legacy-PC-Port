#include "game/level/LFInstall.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/io/File.h"
#include "engine/io/Sha256.h"
#include "engine/platform/Paths.h"

#include "game/config/LFJson.h"

namespace gdl::game {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;

std::optional<Json> settings(const fs::path& path) {
    if (!LFInstall::regular(path) || fs::file_size(path) > 65536) {
        return {};
    }
    auto result = lf::document(readFile(path));
    if (!result || !result->is_object() || result->size() != 2 ||
        !result->contains("schemaVersion") || result->at("schemaVersion") != 1) {
        return {};
    }
    return result;
}

Unexpected<std::string> blocked(const char* reason) {
    return Unexpected(std::string(reason));
}

bool sameFile(const fs::path& file, const LFResource& expected) {
    FileStream input(file);
    if (input.size() != expected.length) {
        return false;
    }
    std::array<u8, 65536> buffer{};
    Sha256 hash;
    while (input.position() < input.size()) {
        const auto n = input.read(buffer);
        if (n == 0u) {
            return false;
        }
        hash.update(std::span(buffer).first(n));
    }
    return hash.hex() == expected.sha256;
}

// Establish an exact allowlist again immediately before retiring a private install.
// No recursive deletion. Player data, Inbox files and browsed sources are never members.
bool ownedFiles(const fs::path& root, const LFEnvelope& pack, std::vector<fs::path>& names) {
    std::map<std::string, const LFResource*> resources;
    for (const auto& r : pack.resources) {
        if (r.kind != LFResourceKind::Preview) {
            resources.emplace(r.id, &r);
        }
    }
    for (const auto& entry : fs::directory_iterator(root)) {
        if (!LFInstall::regular(entry.path())) {
            return false;
        }
        const auto name = paths::utf8(entry.path().filename());
        if (name != "source.lfmod" && name != "receipt.json") {
            const auto found = resources.find(name);
            if (found == resources.end() || !sameFile(entry.path(), *found->second)) {
                return false;
            }
        }
        names.push_back(entry.path().filename());
    }
    return names.size() >= 2;
}
}

Expected<fs::path, std::string> LFInstall::home() {
    try {
        const auto root = paths::executableDirectory();
        const auto file = root / "config" / "lf-folders.json";
        if (fs::symlink_status(file).type() == fs::file_type::not_found) {
            return root / "Campaigns";
        }
        const auto value = settings(file);
        if (!value || !value->contains("root") || !value->at("root").is_string()) {
            return blocked("Check the installer's mod folder setting");
        }
        const auto& text = value->at("root").get_ref<const std::string&>();
        if (text.empty() || text.contains('\0')) {
            return blocked("Choose a local mod folder in the installer");
        }
        const auto parent = paths::fromUtf8(text);
        if (!directory(parent) || !directory(parent / "Campaigns")) {
            return blocked("Restore the selected mod folder");
        }
        return parent / "Campaigns";
    } catch (const std::exception&) {
        return blocked("Check access to the selected mod folder");
    }
}

Expected<std::optional<LFDetails>, std::string> LFInstall::enabled() const {
    try {
        const auto file = m_home / "config.json";
        if (fs::symlink_status(file).type() == fs::file_type::not_found) {
            return std::optional<LFDetails>{};
        }
        const auto config = settings(file);
        if (!config || !config->contains("enabled")) {
            return blocked("Check the campaign configuration");
        }
        const auto& value = config->at("enabled");
        if (value.is_null()) {
            return std::optional<LFDetails>{};
        }
        if (!value.is_object() || value.size() != 4 || !value.contains("displayName") ||
            !value.at("displayName").is_string()) {
            return blocked("Check the enabled campaign setting");
        }
        const auto id = value.value("packageId", "");
        if (!lf::validId(id)) {
            return blocked("Check the enabled campaign setting");
        }
        auto details = review({m_home / "Installed" / id / "source.lfmod", id, true});
        if (!details || details->manifest.campaignId != value.value("campaignId", "") ||
            details->digest != value.value("sha256", "")) {
            return blocked("Restore or disable the selected campaign");
        }
        return std::optional<LFDetails>{std::move(*details)};
    } catch (const std::exception&) {
        return blocked("Check the campaign configuration");
    }
}

std::string LFInstall::enable(const LFDetails* details) {
    try {
        const auto file = m_home / "config.json";
        if (!directory(m_home)) {
            return "Check the campaign configuration";
        }
        if (fs::symlink_status(file).type() != fs::file_type::not_found) {
            const auto previous = settings(file);
            if (!previous || !previous->contains("enabled")) {
                return "Check the campaign configuration";
            }
        }
        Json selected = nullptr;
        if (details) {
            const auto validated = play(*details);
            if (!validated) {
                return validated.error();
            }
            const auto& campaign = (*validated)->campaign();
            selected = {{"packageId", campaign.packageId()}, {"campaignId", campaign.id()},
                        {"displayName", details->manifest.displayName}, {"sha256", details->digest}};
        }
        const auto bytes = Json{{"schemaVersion", 1}, {"enabled", selected}}.dump(2);
        replaceTextFile(file, bytes);
        if (!regular(file) || readTextFile(file) != bytes) {
            return "Cannot verify the campaign setting";
        }
        return {};
    } catch (const std::exception&) {
        return "Check campaign settings permissions";
    }
}

std::string LFInstall::uninstall(const LFDetails& details) {
    try {
        const auto& choice = details.choice;
        if (!choice.installed) {
            return "Select an installed campaign";
        }
        const auto verified = review(choice);
        if (!verified || verified->digest != details.digest) {
            return "Installation changed. Refresh and retry";
        }
        const auto active = enabled();
        if (!active) {
            return active.error();
        }
        const auto pack = [&] {
            FileStream input(choice.file);
            return inspectLFPackage(input);
        }();
        const auto root = choice.file.parent_path();
        std::vector<fs::path> names;
        if (!pack || pack->fileSha256 != details.digest || !ownedFiles(root, *pack, names)) {
            return "Unexpected files. Nothing removed";
        }
        const auto serial = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto retired = m_home / ("retired-" + std::to_string(serial));
        if (fs::exists(retired)) {
            return "Cannot reserve uninstall folder";
        }
        if (*active && (*active)->digest == details.digest) {
            const auto result = enable(nullptr);
            if (!result.empty()) {
                return result;
            }
        }
        fs::rename(root, retired);
        for (const auto& name : names) {
            const auto file = retired / name;
            if (!regular(file) || !fs::remove(file)) {
                return "Disabled. Check remaining campaign files";
            }
        }
        if (!fs::remove(retired)) {
            return "Check remaining campaign files";
        }
        return {};
    } catch (const std::exception&) {
        return "Check campaign folder permissions";
    }
}

}
