#pragma once

#include <array>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

namespace gdl {

inline constexpr VersionNumbers kFirstGameWithAStore{1, 1, 3};

struct StoreIndexKeys {
    static constexpr std::string_view kSchema = "schema";
    static constexpr std::string_view kMinGame = "minGame";
    static constexpr std::string_view kPackages = "packages";

    static constexpr std::array kInOrder{kSchema, kMinGame, kPackages};
};

struct StoreEntryKeys {
    static constexpr std::string_view kId = "id";
    static constexpr std::string_view kAddon = "addon";
    static constexpr std::string_view kVersion = "version";
    static constexpr std::string_view kApi = "api";
    static constexpr std::string_view kDraft = "draft";
    static constexpr std::string_view kGameMin = "gameMin";
    static constexpr std::string_view kIntake = "intake";
    static constexpr std::string_view kClass = "class";
    static constexpr std::string_view kKinds = "kinds";
    static constexpr std::string_view kSize = "size";
    static constexpr std::string_view kTitle = "title";
    static constexpr std::string_view kAuthor = "author";
    static constexpr std::string_view kSummary = "summary";
    static constexpr std::string_view kLicense = "license";
    static constexpr std::string_view kSave = "save";
    static constexpr std::string_view kState = "state";
    static constexpr std::string_view kEnabled = "enabled";
    static constexpr std::string_view kAdopted = "adopted";
    static constexpr std::string_view kRemoving = "removing";
    static constexpr std::string_view kAdded = "added";
    static constexpr std::string_view kUsed = "used";
    static constexpr std::string_view kSettings = "settings";
    static constexpr std::string_view kProblem = "problem";
    static constexpr std::string_view kLastRun = "lastRun";
    static constexpr std::string_view kPreset = "preset";

    static constexpr std::array kInOrder{
        kId,       kAddon, kVersion, kApi,      kDraft,   kGameMin, kIntake, kClass,   kKinds,
        kSize,     kTitle, kAuthor,  kSummary,  kLicense, kSave,    kState,  kEnabled, kAdopted,
        kRemoving, kAdded, kUsed,    kSettings, kProblem, kLastRun, kPreset};
};

enum class StoredState : u8 { Installed, Received };

inline constexpr std::array<std::string_view, 2> kStoredClassWords{"local", "shared"};
inline constexpr std::array<std::string_view, 3> kStoredSaveWords{"none", "play", "more"};
inline constexpr std::array<std::string_view, 2> kStoredStateWords{"installed", "received"};

struct StoredSetting {
    std::string name;
    std::variant<bool, s32, std::string> value;

    bool operator==(const StoredSetting&) const = default;
};

struct CarriedMember {
    std::string key;
    std::string json;

    bool operator==(const CarriedMember&) const = default;
};

struct StoreEntry {
    StoreEntry(const PackageId& packageId, StoredAddonId addonId);

    PackageId id;
    StoredAddonId addon;
    StoredLabels labels;
    u16 intakeRevision = 0;
    u64 fileBytes = 0;
    StoredState state = StoredState::Received;
    bool enabled = false;
    bool adopted = false;
    bool removing = false;
    u32 addedDay = 0;
    u32 usedDay = 0;
    std::vector<StoredSetting> settings;
    std::string problem;
    std::string lastRun;
    std::vector<CarriedMember> carried;

    bool keepsItsLimits() const;

    bool operator==(const StoreEntry&) const = default;
};

struct StoreIndexMemento {
    VersionNumbers minGame = kFirstGameWithAStore;
    std::vector<StoreEntry> entries;
    std::vector<CarriedMember> carried;

    bool keepsItsLimits() const;

    bool operator==(const StoreIndexMemento&) const = default;
};

} // namespace gdl
