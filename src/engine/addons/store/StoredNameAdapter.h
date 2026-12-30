#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

namespace gdl {

inline constexpr std::string_view kPackageSuffix = ".gwad";
inline constexpr std::string_view kPartSuffix = ".part";
inline constexpr usize kStoredDigitsInAByte = 2;

enum class StoreFolder : u8 { Packages, Received, Incoming };

enum class StoreRootFile : u8 {
    Lock,
    Index,
    PendingIndex,
    EarlierIndex,
    PendingEarlierIndex,
    DamagedIndex
};

class StoredAddonId {
public:
    static std::optional<StoredAddonId> fromText(std::string_view text);

    const std::string& text() const noexcept { return m_text; }

    bool operator==(const StoredAddonId&) const = default;

private:
    explicit StoredAddonId(std::string_view text);

    std::string m_text;
};

struct StoredPackageName {
    StoredAddonId addon;
    std::array<u8, StoreLimits::kPackageNameDigits / kStoredDigitsInAByte> firstOfId{};

    bool operator==(const StoredPackageName&) const = default;
};

struct ArrivalName {
    std::array<u8, StoreLimits::kArrivalNameDigits / kStoredDigitsInAByte> drawn{};

    bool operator==(const ArrivalName&) const = default;
};

class StoredNameAdapter {
public:
    static StoredPackageName packageName(const StoredAddonId& addon, const PackageId& package);

    static std::optional<StoredPackageName> packageNameFrom(std::string_view fileName);
    static std::optional<ArrivalName> arrivalNameFrom(std::string_view fileName);

    static std::string textOf(const StoredPackageName& name);
    static std::string textOf(const ArrivalName& name);
    static std::string_view textOf(StoreFolder folder);
    static std::string_view textOf(StoreRootFile file);
};

} // namespace gdl
