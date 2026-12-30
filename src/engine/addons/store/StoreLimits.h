#pragma once

#include <array>
#include <chrono>

#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

namespace gdl {

struct StoreLimits {
    static constexpr u32 kIndexSchema = 1;
    static constexpr usize kMostIndexBytes = 2'097'152;
    static constexpr usize kDeepestIndexJson = 16;
    static constexpr usize kMostObjectMembers = 1'024;

    static constexpr usize kMostEntries = 256;
    static constexpr usize kMostEntryKinds = 64;
    static constexpr usize kMostEntrySettings = 32;
    static constexpr usize kShortestEntryName = 1;
    static constexpr usize kLongestEntryName = 32;
    static constexpr usize kMostPresetFields = 12;
    static constexpr usize kLongestPresetWord = 32;
    static constexpr usize kLeastPackageBytes = 1;
    static constexpr usize kMostPackageBytes = 268'435'456;
    static constexpr u32 kLatestDay = 999'999;
    static constexpr usize kLongestStoredCode = 64;

    static constexpr usize kPackageNameDigits = 16;
    static constexpr usize kArrivalNameDigits = 16;
    static constexpr usize kMostArrivalDraws = 5;
    static constexpr usize kLongestStoredName = 54;

    static constexpr usize kLongestPath = 259;
    static constexpr usize kLongestPathBelowRoot = 64;
    static constexpr usize kLongestRoot = 195;
    static constexpr usize kLongestExportTarget = 254;
    static constexpr usize kMostComparedPartBytes = 65'536;
    static constexpr usize kLongestFileNameBytes = 255;

    static constexpr u32 kLockTries = 5;
    static constexpr std::chrono::milliseconds kLockPause{200};
    static constexpr std::chrono::milliseconds kWaitingLockPause{1'000};
    static constexpr std::chrono::milliseconds kLongestLockWait{90'000};
    static constexpr std::chrono::milliseconds kRefusalPause{200};
    static constexpr std::chrono::milliseconds kLongestRefusalWait{8'000};
    static constexpr u32 kIndexRereads = 5;
    static constexpr std::chrono::milliseconds kIndexRereadPause{200};
    static constexpr u32 kClosingPublishTries = 5;
    static constexpr std::chrono::milliseconds kClosingPublishPause{200};

    static constexpr usize kSpareBytes = 67'108'864;
    static constexpr usize kMostCountedStrangers = 4'096;
    static constexpr usize kMostListedFindings = 8;
    static constexpr usize kMostListedConflicts = 8;
};

static_assert(StoreLimits::kMostEntryKinds >= PackageLimits::kMostProvidedEntries);
static_assert(StoreLimits::kMostEntrySettings >= PackageLimits::kMostSettings);
static_assert(StoreLimits::kShortestEntryName > 0);
static_assert(StoreLimits::kLongestEntryName >= PackageLimits::kLongestName);
static_assert(StoreLimits::kLongestPresetWord >= PackageLimits::kLongestName);
static_assert(StoreLimits::kLeastPackageBytes <= PackageLimits::kLeastPackageBytes);
static_assert(StoreLimits::kMostPackageBytes == PackageLimits::kMostImportedBytes);
static_assert(StoreLimits::kDeepestIndexJson >= PackageLimits::kDeepestJson);
static_assert(StoreLimits::kLongestRoot + StoreLimits::kLongestPathBelowRoot ==
              StoreLimits::kLongestPath);
static_assert(StoreLimits::kMostListedFindings <= PackageLimits::kMostFindings);

inline constexpr std::array kNamedStoreLimits{
    NamedLimit{"index-schema", StoreLimits::kIndexSchema},
    NamedLimit{"most-index-bytes", StoreLimits::kMostIndexBytes},
    NamedLimit{"deepest-index-json", StoreLimits::kDeepestIndexJson},
    NamedLimit{"most-object-members", StoreLimits::kMostObjectMembers},
    NamedLimit{"most-entries", StoreLimits::kMostEntries},
    NamedLimit{"most-entry-kinds", StoreLimits::kMostEntryKinds},
    NamedLimit{"most-entry-settings", StoreLimits::kMostEntrySettings},
    NamedLimit{"shortest-entry-name", StoreLimits::kShortestEntryName},
    NamedLimit{"longest-entry-name", StoreLimits::kLongestEntryName},
    NamedLimit{"most-preset-fields", StoreLimits::kMostPresetFields},
    NamedLimit{"longest-preset-word", StoreLimits::kLongestPresetWord},
    NamedLimit{"least-package-bytes", StoreLimits::kLeastPackageBytes},
    NamedLimit{"most-package-bytes", StoreLimits::kMostPackageBytes},
    NamedLimit{"latest-day", StoreLimits::kLatestDay},
    NamedLimit{"longest-stored-code", StoreLimits::kLongestStoredCode},
    NamedLimit{"package-name-digits", StoreLimits::kPackageNameDigits},
    NamedLimit{"arrival-name-digits", StoreLimits::kArrivalNameDigits},
    NamedLimit{"most-arrival-draws", StoreLimits::kMostArrivalDraws},
    NamedLimit{"longest-stored-name", StoreLimits::kLongestStoredName},
    NamedLimit{"longest-path", StoreLimits::kLongestPath},
    NamedLimit{"longest-path-below-root", StoreLimits::kLongestPathBelowRoot},
    NamedLimit{"longest-root", StoreLimits::kLongestRoot},
    NamedLimit{"longest-export-target", StoreLimits::kLongestExportTarget},
    NamedLimit{"most-compared-part-bytes", StoreLimits::kMostComparedPartBytes},
    NamedLimit{"longest-file-name-bytes", StoreLimits::kLongestFileNameBytes},
    NamedLimit{"lock-tries", StoreLimits::kLockTries},
    NamedLimit{"lock-pause-milliseconds", StoreLimits::kLockPause.count()},
    NamedLimit{"waiting-lock-pause-milliseconds", StoreLimits::kWaitingLockPause.count()},
    NamedLimit{"longest-lock-wait-milliseconds", StoreLimits::kLongestLockWait.count()},
    NamedLimit{"refusal-pause-milliseconds", StoreLimits::kRefusalPause.count()},
    NamedLimit{"longest-refusal-wait-milliseconds", StoreLimits::kLongestRefusalWait.count()},
    NamedLimit{"index-rereads", StoreLimits::kIndexRereads},
    NamedLimit{"index-reread-pause-milliseconds", StoreLimits::kIndexRereadPause.count()},
    NamedLimit{"closing-publish-tries", StoreLimits::kClosingPublishTries},
    NamedLimit{"closing-publish-pause-milliseconds", StoreLimits::kClosingPublishPause.count()},
    NamedLimit{"spare-bytes", StoreLimits::kSpareBytes},
    NamedLimit{"most-counted-strangers", StoreLimits::kMostCountedStrangers},
    NamedLimit{"most-listed-findings", StoreLimits::kMostListedFindings},
    NamedLimit{"most-listed-conflicts", StoreLimits::kMostListedConflicts},
};

} // namespace gdl
