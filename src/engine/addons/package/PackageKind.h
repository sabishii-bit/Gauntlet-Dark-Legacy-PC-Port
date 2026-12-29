#pragma once

#include <span>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

namespace gdl {

enum class PackageClass : u8 { Local, Shared };

enum class PartRole : u8 { Definition };

enum class KindSite : u8 { Presentation, Lane, Step, Host, Room, Opening, Display };

enum class SaveEffect : u8 { None, Play, More };

enum class KindFieldForm : u8 {
    Part,
    PaletteName,
    Name,
    Word,
    Boolean,
    Integer,
    Decimal,
    Position,
    Record,
    RecordList,
    LevelMap
};

enum class EmptyMark : u8 { NotOptional, MeansAbsent, IsRefused };

enum class LenderRule : u8 { Optional, Refused, Required };

inline constexpr std::span<const std::string_view> kNoWords;

struct PartRoleRow {
    PartRole role = PartRole::Definition;
    std::string_view suffix;
    u16 firstLevel = 0;
    u32 cap = 0;
};

struct PaletteScopeRow {
    std::string_view source;
    std::string_view scope;
};

struct PaletteKindRow {
    std::string_view name;
    u16 firstLevel = 0;
    std::span<const PaletteScopeRow> scopes;
    LenderRule lender = LenderRule::Optional;
};

struct KindFieldList;
extern const KindFieldList kNoFields;

struct KindField {
    std::string_view key;
    KindFieldForm form = KindFieldForm::Part;
    bool required = false;
    u16 firstLevel = 0;
    EmptyMark emptyMark = EmptyMark::NotOptional;
    std::span<const std::string_view> words = kNoWords;
    PartRole role = PartRole::Definition;
    s64 low = 0;
    s64 high = 0;
    AddonWord boundsReason = AddonWord::Range;
    const KindFieldList& nested = kNoFields;
};

struct KindFieldList {
    std::span<const KindField> rows;
};

inline constexpr KindFieldList kNoFields;

struct KindLevel {
    u16 level = 0;
    std::span<const std::string_view> sources = kNoWords;
    u16 schema = 0;
};

inline constexpr std::span<const KindLevel> kNoLevels;

struct PackageKind {
    std::string_view name;
    u8 number = 0;
    PackageClass packageClass = PackageClass::Local;
    bool shipped = false;
    KindSite site = KindSite::Presentation;
    SaveEffect saveEffect = SaveEffect::None;
    std::span<const KindField> fields = kNoFields.rows;
    std::span<const KindLevel> levels = kNoLevels;
};

} // namespace gdl
