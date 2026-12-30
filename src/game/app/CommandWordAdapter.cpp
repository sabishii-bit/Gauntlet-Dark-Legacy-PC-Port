#include "game/app/CommandWordAdapter.h"

#include <span>

#ifdef _WIN32
#include <algorithm>
#include <bit>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// clang-format off
#include <windows.h> // IWYU pragma: keep

#include <shellapi.h>
// clang-format on

#include "engine/core/Types.h"
#endif

namespace gdl::game {

namespace {

template <class Word> std::span<Word> afterTheName(std::span<Word> arguments) {
    return arguments.empty() ? arguments : arguments.subspan(1);
}

#ifdef _WIN32

struct LocalMemoryCloser {
    void operator()(HLOCAL memory) const { LocalFree(memory); }
};

std::optional<std::string> utf8Of(std::wstring_view units, DWORD rule) {
    const auto unitCount = static_cast<int>(units.size());
    const int length =
        WideCharToMultiByte(CP_UTF8, rule, units.data(), unitCount, nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return std::nullopt;
    }
    std::string bytes(static_cast<usize>(length), '\0');
    WideCharToMultiByte(CP_UTF8, rule, units.data(), unitCount, bytes.data(), length, nullptr,
                        nullptr);
    return bytes;
}

#endif

} // namespace

CommandWords CommandWordAdapter::fromProcess(std::span<const char* const> arguments) {
#ifdef _WIN32
    int count = 0;
    wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide != nullptr) {
        const std::unique_ptr<void, LocalMemoryCloser> owned(std::bit_cast<HLOCAL>(wide));
        return fromUtf16({wide, static_cast<usize>(std::max(count, 0))});
    }
#endif
    return fromBytes(arguments);
}

CommandWords CommandWordAdapter::fromBytes(std::span<const char* const> arguments) {
    const auto given = afterTheName(arguments);
    return {.words = {given.begin(), given.end()}, .unsoundWord = std::nullopt};
}

#ifdef _WIN32
CommandWords CommandWordAdapter::fromUtf16(std::span<const wchar_t* const> arguments) {
    CommandWords line;
    for (const std::wstring_view units : afterTheName(arguments)) {
        std::optional<std::string> word =
            units.empty() ? std::string{} : utf8Of(units, WC_ERR_INVALID_CHARS);
        if (!word) {
            word = utf8Of(units, 0).value_or(std::string{});
            if (!line.unsoundWord) {
                line.unsoundWord = word;
            }
        }
        line.words.push_back(std::move(*word));
    }
    return line;
}
#endif

} // namespace gdl::game
