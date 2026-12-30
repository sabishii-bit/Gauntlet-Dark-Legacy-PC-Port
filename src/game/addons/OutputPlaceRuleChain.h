#pragma once

#include <filesystem>
#include <optional>

namespace gdl::game {

class OutputPlaceRuleChain {
public:
    explicit OutputPlaceRuleChain(const std::filesystem::path& installation);

    bool refuses(const std::filesystem::path& output) const;

    static bool isInStore(const std::filesystem::path& store, const std::filesystem::path& output);

private:
    std::optional<std::filesystem::path> m_installedStore;
};

} // namespace gdl::game
