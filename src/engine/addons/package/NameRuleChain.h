#pragma once

#include <array>
#include <optional>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

inline constexpr std::string_view kManifestPartName = "addon.json";

enum class PartFolder : u8 { Local, Shared };

struct PartNameFault {
    AddonCode code = AddonCode::End;
    usize at = 0;

    bool operator==(const PartNameFault& other) const = default;
};

std::optional<PartNameFault> firstPartNameFault(const CheckedBytesProxy& name);
std::optional<PartNameFault> laterPartNameFault(const CheckedBytesProxy& name);
std::optional<PartFolder> partFolder(const CheckedBytesProxy& name);

inline constexpr std::array<std::string_view, 11> kReservedAddonIds{
    "game", "base", "self", "gdl", "n64", "dc", "addon", "assets", "local", "shared", "end"};

struct WrittenText {
    WrittenText(const CheckedBytesProxy& written, usize characterCount) noexcept;

    CheckedBytesProxy bytes;
    usize characters;
};

std::optional<AddonWord> addonIdFault(const WrittenText& id);
bool isWellFormedName(const WrittenText& name);
std::optional<AddonWord> textFault(const WrittenText& text, usize longest);

} // namespace gdl
