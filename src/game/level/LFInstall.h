#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "game/level/LFCampaign.h"
#include "game/level/LFPackage.h"

namespace gdl::game {
struct LFChoice {
    std::filesystem::path file;
    std::string package;
    bool installed = false;
};

struct LFDetails {
    LFChoice choice;
    LFManifest manifest;
    std::string digest;
    std::string issue;
    std::vector<u8> preview;
    u32 width = 0;
    u32 height = 0;
};

class LFSession {
public:
    ~LFSession();
    LFSession(const LFSession&) = delete;
    LFSession& operator=(const LFSession&) = delete;
    std::filesystem::path root() const { return m_scratch / "Gauntlet"; }
    const LFCampaign& campaign() const { return *m_campaign; }

private:
    friend class LFInstall;
    LFSession();
    std::filesystem::path m_scratch;
    std::unique_ptr<LFCampaign> m_campaign;
    struct Lease;
    std::unique_ptr<Lease> m_lease;
};

/** Filesystem transactions belong to the game. Paths derive only from the configured
 * roots and checked identifiers. Input files are always opened again at commit. */
class LFInstall {
public:
    LFInstall(std::filesystem::path home, std::filesystem::path stock, LevelCatalog levels);
    Expected<std::vector<LFChoice>, std::string> list(bool inbox = true) const;
    bool overflow() const { return m_overflow; }
    Expected<LFDetails, std::string> review(const LFChoice& choice) const;
    std::string install(const LFDetails& reviewed);
    Expected<std::unique_ptr<LFSession>, std::string> play(const LFDetails& reviewed);
    static Expected<std::filesystem::path, std::string> home();
    Expected<std::optional<LFDetails>, std::string> enabled() const;
    std::string enable(const LFDetails* details);
    std::string uninstall(const LFDetails& details);
    std::string last() const;
    void remember(const LFCampaign& campaign) const;
    static bool regular(const std::filesystem::path& path);
    static bool makePrivate(const std::filesystem::path& directory);
    static bool directory(const std::filesystem::path& path);
    static bool copy(const std::filesystem::path& source, const std::filesystem::path& target,
                     u64 length, const std::string& hash);
private:
    Expected<std::unique_ptr<LFSession>, std::string> prepare(const LFDetails& reviewed,
                                                               bool installing);
    std::filesystem::path m_home;
    std::filesystem::path m_stock;
    LevelCatalog m_levels;
    mutable bool m_overflow = false;
};
}
