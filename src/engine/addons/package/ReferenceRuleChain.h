#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

inline constexpr std::string_view kBaseSource = "base";

struct ReferenceSources {
    std::span<const std::string_view> expansions = kNoWords;
    std::array<bool, kMostExpansionWords> declared{};
};

enum class ReferenceRule : u8 { Spelling, Source, Expansion };

struct ReferenceFault {
    ReferenceRule rule = ReferenceRule::Spelling;
    usize at = 0;

    bool operator==(const ReferenceFault& other) const = default;
};

struct LevelKeyRuling {
    LevelKey key;
    std::optional<ReferenceFault> fault;
};

struct PaletteReferenceRuling {
    PaletteReference reference;
    std::optional<ReferenceFault> fault;
};

LevelKeyRuling judgeLevelKey(const CheckedBytesProxy& document, const JsonText& text,
                             std::span<const std::string_view> allowed,
                             const ReferenceSources& sources);
PaletteReferenceRuling judgePaletteReference(const CheckedBytesProxy& document,
                                             const JsonText& text,
                                             std::span<const PaletteScopeRow> allowed,
                                             const ReferenceSources& sources);

} // namespace gdl
