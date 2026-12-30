#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"

namespace gdl::game {

class AddonVerbRequestBuilder {
public:
    static std::optional<AddonVerbRequest> build(std::span<const std::string_view> words);

private:
    AddonVerbRequestBuilder(std::span<const std::string_view> words, usize verbPlace,
                            AddonVerb verb);

    AddonVerbRequest walk();
    void takeWord(usize place);
    void takeArgument(std::string_view word);
    void takeOption(std::string_view word);
    void applyOption(const AddonOptionRow& option, std::string_view value);
    void applyReport(const AddonOptionRow& option, std::string_view value);
    void applyDepth(const AddonOptionRow& option, std::string_view value);
    void applySetting(std::string_view value);
    void applyStore(const AddonOptionRow& option, std::string_view value);
    void applyGameOption(const AddonOptionRow& option, std::string_view value);
    void takePath(std::string_view word);
    bool isPlaceOfAnotherFile(const std::filesystem::path& report) const;
    void markFault(std::string_view word);

    std::span<const std::string_view> m_words;
    usize m_verbPlace;
    usize m_next = 0;
    std::vector<std::filesystem::path> m_paths;
    AddonVerbRequest m_request;
};

} // namespace gdl::game
