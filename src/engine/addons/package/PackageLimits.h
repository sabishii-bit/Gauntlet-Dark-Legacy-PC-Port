#pragma once

#include <array>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl {

struct PackageLimits {
    static constexpr usize kHeaderBytes = 16;
    static constexpr usize kLeastHeaderPrefixBytes = 10;
    static constexpr usize kLeastPackageBytes = 31;
    static constexpr usize kMostImportedBytes = 268'435'456;
    static constexpr usize kMostParts = 256;
    static constexpr usize kLongestPartName = 64;
    static constexpr usize kLongestPartSuffix = 8;
    static constexpr usize kLeastIndexBytes = 15;
    static constexpr usize kMostIndexBytes = 17'610;
    static constexpr usize kChunkBytes = 65'536;
    static constexpr usize kHashBytes = 32;
    static constexpr usize kMostChunks = 4'096;

    static constexpr u16 kFormatNumber = 1;
    static constexpr u32 kIntakeRevision = 1;

    static constexpr usize kMostManifestBytes = 32'768;
    static constexpr usize kMostManifestSourceBytes = 131'072;
    static constexpr usize kMostDefinitionBytes = 1'048'576;
    static constexpr usize kMostDefinitionSourceBytes = 4'194'304;

    static constexpr usize kDeepestJson = 8;
    static constexpr usize kLongestJsonString = 255;
    static constexpr usize kMostIntegerDigits = 10;
    static constexpr usize kMostFractionDigits = 4;
    static constexpr usize kDecimalScale = 10'000;

    static constexpr usize kShortestAddonId = 3;
    static constexpr usize kLongestAddonId = 32;
    static constexpr usize kLongestName = 32;
    static constexpr usize kLongestTitle = 48;
    static constexpr usize kLongestAuthor = 48;
    static constexpr usize kLongestSummary = 160;
    static constexpr usize kLongestLicense = 32;
    static constexpr usize kLongestLabel = 48;

    static constexpr usize kMostModules = 16;
    static constexpr usize kMostProvidedEntries = 64;
    static constexpr usize kMostPaletteEntries = 64;
    static constexpr usize kMostSettings = 16;
    static constexpr usize kMostRoomSettings = 8;
    static constexpr usize kFewestChoices = 2;
    static constexpr usize kMostChoices = 16;

    static constexpr usize kLongestLevelName = 16;
    static constexpr usize kLongestReferenceScope = 48;
    static constexpr usize kMostScopeSegments = 4;
    static constexpr usize kLongestReferenceObject = 32;

    static constexpr usize kMostQuotedCharacters = 32;
    static constexpr usize kMostNearestCandidates = 64;
    static constexpr usize kLongestNearestCandidate = 32;
    static constexpr usize kFarthestNearestWord = 2;

    static constexpr usize kMostFindings = 100;
    static constexpr usize kMostFolderEntries = 4'096;
};

static_assert(PackageLimits::kMostIndexBytes ==
              PackageLimits::kLeastIndexBytes +
                  (PackageLimits::kMostParts - 1) *
                      (sizeof(u8) + PackageLimits::kLongestPartName + sizeof(u32)));
static_assert(PackageLimits::kMostChunks ==
              PackageLimits::kMostImportedBytes / PackageLimits::kChunkBytes);
static_assert(PackageLimits::kLeastPackageBytes ==
              PackageLimits::kHeaderBytes + PackageLimits::kLeastIndexBytes);
static_assert(PackageLimits::kHeaderBytes + PackageLimits::kMostIndexBytes +
                  PackageLimits::kMostManifestBytes <=
              PackageLimits::kChunkBytes);
static_assert(PackageLimits::kMostImportedBytes < 0x8000'0000);

struct NamedLimit {
    std::string_view name;
    u64 value = 0;
};

inline constexpr std::array kNamedLimits{
    NamedLimit{"header-bytes", PackageLimits::kHeaderBytes},
    NamedLimit{"least-header-prefix-bytes", PackageLimits::kLeastHeaderPrefixBytes},
    NamedLimit{"least-package-bytes", PackageLimits::kLeastPackageBytes},
    NamedLimit{"most-imported-bytes", PackageLimits::kMostImportedBytes},
    NamedLimit{"most-parts", PackageLimits::kMostParts},
    NamedLimit{"longest-part-name", PackageLimits::kLongestPartName},
    NamedLimit{"longest-part-suffix", PackageLimits::kLongestPartSuffix},
    NamedLimit{"least-index-bytes", PackageLimits::kLeastIndexBytes},
    NamedLimit{"most-index-bytes", PackageLimits::kMostIndexBytes},
    NamedLimit{"chunk-bytes", PackageLimits::kChunkBytes},
    NamedLimit{"hash-bytes", PackageLimits::kHashBytes},
    NamedLimit{"most-chunks", PackageLimits::kMostChunks},
    NamedLimit{"format-number", PackageLimits::kFormatNumber},
    NamedLimit{"intake-revision", PackageLimits::kIntakeRevision},
    NamedLimit{"most-manifest-bytes", PackageLimits::kMostManifestBytes},
    NamedLimit{"most-manifest-source-bytes", PackageLimits::kMostManifestSourceBytes},
    NamedLimit{"most-definition-bytes", PackageLimits::kMostDefinitionBytes},
    NamedLimit{"most-definition-source-bytes", PackageLimits::kMostDefinitionSourceBytes},
    NamedLimit{"deepest-json", PackageLimits::kDeepestJson},
    NamedLimit{"longest-json-string", PackageLimits::kLongestJsonString},
    NamedLimit{"most-integer-digits", PackageLimits::kMostIntegerDigits},
    NamedLimit{"most-fraction-digits", PackageLimits::kMostFractionDigits},
    NamedLimit{"decimal-scale", PackageLimits::kDecimalScale},
    NamedLimit{"shortest-addon-id", PackageLimits::kShortestAddonId},
    NamedLimit{"longest-addon-id", PackageLimits::kLongestAddonId},
    NamedLimit{"longest-name", PackageLimits::kLongestName},
    NamedLimit{"longest-title", PackageLimits::kLongestTitle},
    NamedLimit{"longest-author", PackageLimits::kLongestAuthor},
    NamedLimit{"longest-summary", PackageLimits::kLongestSummary},
    NamedLimit{"longest-license", PackageLimits::kLongestLicense},
    NamedLimit{"longest-label", PackageLimits::kLongestLabel},
    NamedLimit{"most-modules", PackageLimits::kMostModules},
    NamedLimit{"most-provided-entries", PackageLimits::kMostProvidedEntries},
    NamedLimit{"most-palette-entries", PackageLimits::kMostPaletteEntries},
    NamedLimit{"most-settings", PackageLimits::kMostSettings},
    NamedLimit{"most-room-settings", PackageLimits::kMostRoomSettings},
    NamedLimit{"fewest-choices", PackageLimits::kFewestChoices},
    NamedLimit{"most-choices", PackageLimits::kMostChoices},
    NamedLimit{"longest-level-name", PackageLimits::kLongestLevelName},
    NamedLimit{"longest-reference-scope", PackageLimits::kLongestReferenceScope},
    NamedLimit{"most-scope-segments", PackageLimits::kMostScopeSegments},
    NamedLimit{"longest-reference-object", PackageLimits::kLongestReferenceObject},
    NamedLimit{"most-quoted-characters", PackageLimits::kMostQuotedCharacters},
    NamedLimit{"most-nearest-candidates", PackageLimits::kMostNearestCandidates},
    NamedLimit{"longest-nearest-candidate", PackageLimits::kLongestNearestCandidate},
    NamedLimit{"farthest-nearest-word", PackageLimits::kFarthestNearestWord},
    NamedLimit{"most-findings", PackageLimits::kMostFindings},
    NamedLimit{"most-folder-entries", PackageLimits::kMostFolderEntries},
};

} // namespace gdl
