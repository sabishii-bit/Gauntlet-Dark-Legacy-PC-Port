#include "engine/addons/package/KindTablePinVisitor.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/PackageKindCatalog.h"

namespace gdl::test {

namespace {

constexpr std::array<std::string_view, 2> kClasses{"local", "shared"};
constexpr std::array<std::string_view, 1> kRoles{"definition"};
constexpr std::array<std::string_view, 7> kSites{"presentation", "lane",    "step",   "host",
                                                 "room",         "opening", "display"};
constexpr std::array<std::string_view, 3> kSaveEffects{"none", "play", "more"};
constexpr std::array<std::string_view, 11> kForms{"part",    "palette-name", "name",     "word",
                                                  "boolean", "integer",      "decimal",  "position",
                                                  "record",  "record-list",  "level-map"};
constexpr std::array<std::string_view, 3> kEmptyMarks{"not-optional", "means-absent", "is-refused"};
constexpr std::array<std::string_view, 3> kLenderRules{"optional", "refused", "required"};

template <typename Value, usize Count>
std::string_view spelled(const std::array<std::string_view, Count>& spellings, Value value) {
    return spellings.at(static_cast<usize>(value));
}

std::string joined(std::span<const std::string_view> words) {
    std::string text;
    for (const std::string_view word : words) {
        text += text.empty() ? "" : ",";
        text += word;
    }
    return text;
}

std::string joined(std::span<const PaletteScopeRow> scopes) {
    std::string text;
    for (const PaletteScopeRow& row : scopes) {
        text += std::format("{}{}:{}", text.empty() ? "" : ",", row.source, row.scope);
    }
    return text;
}

std::string columnsInUse(const KindField& field) {
    std::string text;
    if (!field.words.empty()) {
        text += " words=" + joined(field.words);
    }
    if (field.form == KindFieldForm::Part) {
        text += std::format(" role={}", spelled(kRoles, field.role));
    }
    if (field.low != 0 || field.high != 0) {
        text += std::format(" low={} high={} reason={}", field.low, field.high,
                            AddonCodeFlyweight::spelling(field.boundsReason));
    }
    return text;
}

} // namespace

void KindTablePinVisitor::visitRoles(std::span<const PartRoleRow> roles) {
    for (const PartRoleRow& row : roles) {
        if (row.firstLevel <= m_level) {
            m_text += std::format("role {} since={} suffix={}\n", spelled(kRoles, row.role),
                                  row.firstLevel, row.suffix);
        }
    }
}

void KindTablePinVisitor::visitPaletteKinds(std::span<const PaletteKindRow> paletteKinds) {
    for (const PaletteKindRow& row : paletteKinds) {
        if (row.firstLevel <= m_level) {
            m_text +=
                std::format("palette-kind {} since={} scopes={} lender={}\n", row.name,
                            row.firstLevel, joined(row.scopes), spelled(kLenderRules, row.lender));
        }
    }
}

void KindTablePinVisitor::visitKinds(std::span<const PackageKind> kinds) {
    std::vector<PackageKind> inOrder(kinds.begin(), kinds.end());
    std::ranges::sort(inOrder, {}, &PackageKind::number);
    for (const PackageKind& kind : inOrder) {
        if (const std::optional<KindLevel> level = rowOfLevel(kind, m_level); level.has_value()) {
            visitKind(kind, *level);
        }
    }
}

const std::string& KindTablePinVisitor::text() const noexcept {
    return m_text;
}

std::string_view KindTablePinVisitor::spelling(EmptyMark mark) {
    return spelled(kEmptyMarks, mark);
}

void KindTablePinVisitor::visitKind(const PackageKind& kind, const KindLevel& level) {
    m_text +=
        std::format("kind {} number={} since={} class={} site={} save={} sources={} schema={}\n",
                    kind.name, kind.number, kind.levels.front().level,
                    spelled(kClasses, kind.packageClass), spelled(kSites, kind.site),
                    spelled(kSaveEffects, kind.saveEffect), joined(level.sources), level.schema);
    visitFields(kind.fields, std::string(kind.name));
}

void KindTablePinVisitor::visitFields(std::span<const KindField> fields, const std::string& path) {
    for (const KindField& field : fields) {
        if (field.firstLevel <= m_level) {
            const std::string place = std::format("{}/{}", path, field.key);
            m_text +=
                std::format("field {} form={} {} since={} empty={}{}\n", place,
                            spelled(kForms, field.form), field.required ? "required" : "optional",
                            field.firstLevel, spelling(field.emptyMark), columnsInUse(field));
            visitFields(field.nested.rows, place);
        }
    }
}

} // namespace gdl::test
