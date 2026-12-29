#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct DefinitionRuleSet {
    const PackageKind& kind;
    std::span<const KindField> fields;
    usize partField = 0;
    u16 level = 0;
    ReferenceSources sources;
    std::string_view partName;
};

class DefinitionDirector {
public:
    DefinitionDirector(const CheckedBytesProxy& text, const DefinitionRuleSet& rules,
                       DefinitionBuilder& builder);
    static DefinitionDirector overSourceText(const CheckedBytesProxy& text,
                                             const DefinitionRuleSet& rules,
                                             DefinitionBuilder& builder);

    std::optional<PackageRefusal> construct();
    SourceFindings constructAll();

private:
    struct Slot {
        std::span<const KindField> fields;
        usize index = 0;
        std::optional<JsonText> level = std::nullopt;
    };

    struct OpenForm {
        DefinitionForm form = DefinitionForm::Document;
        Slot slot;
        usize opening = 0;
        usize found = 0;
        usize refusals = 0;
        std::array<std::optional<usize>, JsonShapeDecorator::kMostRows> places{};
    };

    DefinitionDirector(const CheckedBytesProxy& text, const DefinitionRuleSet& rules,
                       DefinitionBuilder& builder, JsonShapeDecorator shape);

    void walk();
    void takeStep();
    void takeFormat();
    void walkRecord(const OpenForm& open);
    void walkList(OpenForm& open);
    void walkLevelMap(OpenForm& open);

    void takeValue(const Slot& slot);
    void takeName(const Slot& slot);
    void takeWord(const Slot& slot);
    void takeBoolean(const Slot& slot);
    void takeNumber(const Slot& slot);
    void takePosition(const Slot& slot);

    void openRecord(DefinitionForm form, const Slot& slot);
    void openForm(DefinitionForm form, const Slot& slot, usize refusals);
    bool countsOneMore(OpenForm& open);
    void closeCounted(const OpenForm& open);
    void closeForm(const OpenForm& open);
    PackageRefusal inTheDefinition(PackageRefusal refusal) const;

    std::optional<LevelKey> readLevel(const JsonText& written);
    std::optional<DefinitionFault> openLevel(const LevelKey& level);

    DefinitionMember memberAt(const Slot& slot, usize place);
    void judge(const std::optional<DefinitionFault>& fault, const Slot& slot, usize place);
    void refuseField(const RefusalValue& key, usize place, AddonWord reason);
    void refuseCount(usize opening, usize found, u64 limit);
    RefusalValue keyOf(const Slot& slot) const;

    CheckedBytesProxy m_text;
    DefinitionRuleSet m_rules;
    KindLevel m_level;
    DefinitionBuilder& m_builder;
    JsonShapeDecorator m_shape;
    std::array<OpenForm, PackageLimits::kDeepestJson> m_open{};
    std::array<std::vector<JsonKeyRow>, PackageLimits::kDeepestJson + 1> m_rows{};
    usize m_depth = 0;
    std::string m_word;
    std::string m_source;
};

} // namespace gdl
