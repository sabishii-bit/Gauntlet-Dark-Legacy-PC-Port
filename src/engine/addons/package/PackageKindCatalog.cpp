#include "engine/addons/package/PackageKindCatalog.h"

#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

constexpr usize kShortestName = 3;
constexpr usize kLongestName = 24;
constexpr u8 kHighestNumber = 63;

struct FieldSurvey {
    bool sound = true;
    bool holdsDefinition = false;
};

bool isKindName(std::string_view name) {
    bool allowed = name.size() >= kShortestName && name.size() <= kLongestName;
    for (const char character : name) {
        allowed = allowed && ((character >= 'a' && character <= 'z') || character == '-');
    }
    return allowed;
}

bool isAllowedEffect(const PackageKind& kind) {
    return kind.saveEffect == SaveEffect::None ||
           (kind.saveEffect == SaveEffect::Play && kind.packageClass == PackageClass::Shared);
}

bool reachesTheHighestLevel(std::span<const KindLevel> levels, u16 highest) {
    bool gapless = !levels.empty();
    u32 next = 0;
    for (const KindLevel& row : levels) {
        gapless = gapless && row.level != 0 && (next == 0 || row.level == next);
        next = u32{row.level} + 1;
    }
    return gapless && next == u32{highest} + 1;
}

u16 firstLevel(std::span<const KindLevel> levels, u16 highest) {
    u16 first = highest;
    for (const KindLevel& row : levels) {
        first = row.level < first ? row.level : first;
    }
    return first;
}

bool isMarkedAsItsFormAsks(const KindField& field) {
    const bool canBeEmpty =
        field.form == KindFieldForm::RecordList || field.form == KindFieldForm::LevelMap;
    return (canBeEmpty && !field.required) == (field.emptyMark != EmptyMark::NotOptional);
}

bool hasRepeatedKey(std::span<const KindField> fields) {
    std::vector<std::string_view> keys;
    bool repeated = false;
    for (const KindField& field : fields) {
        for (const std::string_view key : keys) {
            repeated = repeated || key == field.key;
        }
        keys.push_back(field.key);
    }
    return repeated;
}

FieldSurvey survey(const PackageKind& kind, u16 highest) {
    const u16 first = firstLevel(kind.levels, highest);
    FieldSurvey result;
    std::vector<std::span<const KindField>> lists{kind.fields};
    for (usize index = 0; index < lists.size(); ++index) {
        const std::span<const KindField> list = lists.at(index);
        result.sound = result.sound && !hasRepeatedKey(list);
        for (const KindField& field : list) {
            result.sound = result.sound && field.firstLevel >= first &&
                           field.firstLevel <= highest && isMarkedAsItsFormAsks(field);
            result.holdsDefinition = result.holdsDefinition || (field.form == KindFieldForm::Part &&
                                                                field.role == PartRole::Definition);
            lists.push_back(field.nested.rows);
        }
    }
    return result;
}

bool isSoundOpenRow(const PackageKind& kind, u16 highest) {
    const FieldSurvey fields = survey(kind, highest);
    bool numbered = true;
    for (const KindLevel& row : kind.levels) {
        numbered = numbered && (row.schema != 0) == fields.holdsDefinition;
    }
    return fields.sound && numbered && reachesTheHighestLevel(kind.levels, highest);
}

bool isSoundClosedRow(const PackageKind& kind) {
    return kind.levels.empty() && kind.fields.empty();
}

} // namespace

const KindField& fieldAt(std::span<const KindField> fields, usize index) {
    usize place = 0;
    for (const KindField& field : fields) {
        if (place == index) {
            return field;
        }
        ++place;
    }
    throw CheckedAccessError(AccessFault::Range);
}

std::optional<KindLevel> rowOfLevel(const PackageKind& kind, u16 level) {
    for (const KindLevel& row : kind.levels) {
        if (row.level == level) {
            return row;
        }
    }
    return std::nullopt;
}

PackageKindCatalog::PackageKindCatalog(u16 highestLevel, std::span<const PartRoleRow> roles,
                                       std::span<const PaletteKindRow> paletteKinds) noexcept
    : m_highestLevel(highestLevel), m_roles(roles), m_paletteKinds(paletteKinds) {}

bool PackageKindCatalog::add(const PackageKind& kind) {
    const bool sound =
        isKindName(kind.name) && kind.number <= kHighestNumber && !indexOfName(kind.name) &&
        !indexOfNumber(kind.number) && isAllowedEffect(kind) &&
        (kind.shipped ? isSoundOpenRow(kind, m_highestLevel) : isSoundClosedRow(kind));
    if (sound) {
        m_kinds.push_back(kind);
    }
    return sound;
}

std::span<const PackageKind> PackageKindCatalog::all() const noexcept {
    return m_kinds;
}

const PackageKind& PackageKindCatalog::kind(usize index) const {
    return m_kinds.at(index);
}

std::optional<usize> PackageKindCatalog::indexOfName(std::string_view name) const {
    for (usize index = 0; index < m_kinds.size(); ++index) {
        if (m_kinds.at(index).name == name) {
            return index;
        }
    }
    return std::nullopt;
}

std::optional<usize> PackageKindCatalog::indexOfNumber(u8 number) const {
    for (usize index = 0; index < m_kinds.size(); ++index) {
        if (m_kinds.at(index).number == number) {
            return index;
        }
    }
    return std::nullopt;
}

u16 PackageKindCatalog::highestLevel() const noexcept {
    return m_highestLevel;
}

std::span<const PartRoleRow> PackageKindCatalog::roles() const noexcept {
    return m_roles;
}

std::span<const PaletteKindRow> PackageKindCatalog::paletteKinds() const noexcept {
    return m_paletteKinds;
}

} // namespace gdl
