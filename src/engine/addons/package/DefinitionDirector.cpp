#include "engine/addons/package/DefinitionDirector.h"

#include <utility>

#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

constexpr std::string_view kFormatKey = "format";
constexpr usize kFormatRows = 1;

void demand(bool kept) {
    if (!kept) {
        throw CheckedAccessError(AccessFault::Range);
    }
}

RefusalValue numberValue(s64 number) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = number};
}

KindLevel levelOf(const PackageKind& kind, u16 level) {
    const std::optional<KindLevel> row = rowOfLevel(kind, level);
    if (!row.has_value()) {
        throw CheckedAccessError(AccessFault::Range);
    }
    return *row;
}

bool isWithin(const KindField& field, s64 number) {
    return number >= field.low && number <= field.high;
}

bool holdsFields(DefinitionForm form) {
    return form == DefinitionForm::Document || form == DefinitionForm::Record ||
           form == DefinitionForm::Entry;
}

} // namespace

DefinitionDirector::DefinitionDirector(const CheckedBytesProxy& text,
                                       const DefinitionRuleSet& rules, DefinitionBuilder& builder)
    : DefinitionDirector(text, rules, builder, JsonShapeDecorator::overPackageText(text)) {}

DefinitionDirector DefinitionDirector::overSourceText(const CheckedBytesProxy& text,
                                                      const DefinitionRuleSet& rules,
                                                      DefinitionBuilder& builder) {
    return {text, rules, builder, JsonShapeDecorator::overSourceText(text)};
}

DefinitionDirector::DefinitionDirector(const CheckedBytesProxy& text,
                                       const DefinitionRuleSet& rules, DefinitionBuilder& builder,
                                       JsonShapeDecorator shape)
    : m_text(text), m_rules(rules), m_level(levelOf(rules.kind, rules.level)), m_builder(builder),
      m_shape(std::move(shape)) {}

std::optional<PackageRefusal> DefinitionDirector::construct() {
    walk();
    const std::optional<PackageRefusal>& refusal = m_shape.refusal();
    if (refusal.has_value()) {
        return inTheDefinition(*refusal);
    }
    if (m_builder.saveEffect() > m_rules.kind.saveEffect) {
        return PackageRefusal{.code = AddonCode::IntakeInternal,
                              .stage = IntakeStage::S5,
                              .values = {RefusalValue::ofWord(AddonWord::S5)}};
    }
    return std::nullopt;
}

SourceFindings DefinitionDirector::constructAll() {
    walk();
    SourceFindings findings = m_shape.takeFindings();
    for (PackageRefusal& refusal : findings.refusals) {
        refusal = inTheDefinition(std::move(refusal));
    }
    return findings;
}

void DefinitionDirector::walk() {
    m_shape.declareLevel(m_rules.level);
    openRecord(DefinitionForm::Document,
               Slot{.fields = m_rules.fields, .index = m_rules.partField});
    m_shape.passOver(m_depth);
    while (m_depth > 0 && !m_shape.refusal().has_value()) {
        takeStep();
        m_shape.passOver(m_depth);
    }
    m_shape.endDocument();
}

void DefinitionDirector::takeStep() {
    OpenForm& open = m_open.at(m_depth - 1);
    switch (open.form) {
    case DefinitionForm::List: walkList(open); return;
    case DefinitionForm::LevelMap: walkLevelMap(open); return;
    default: walkRecord(open);
    }
}

void DefinitionDirector::takeFormat() {
    std::optional<s64> format;
    if (m_shape.nextMemberIs(kFormatKey) && m_shape.nextMember().has_value()) {
        format = m_shape.readInteger();
    }
    if (format != s64{m_level.schema}) {
        m_shape.refuse(
            PackageRefusal{.code = AddonCode::DefinitionFormat,
                           .place = m_shape.place(),
                           .values = {format.has_value() ? numberValue(*format) : RefusalValue{},
                                      numberValue(m_level.schema)}});
    }
}

void DefinitionDirector::walkRecord(const OpenForm& open) {
    const std::optional<usize> row = m_shape.nextMember();
    if (!row.has_value()) {
        closeForm(open);
        return;
    }
    const usize before = open.form == DefinitionForm::Document ? kFormatRows : 0;
    takeValue(Slot{.fields = fieldAt(open.slot.fields, open.slot.index).nested.rows,
                   .index = *row - before});
}

void DefinitionDirector::walkList(OpenForm& open) {
    if (!m_shape.nextElement()) {
        closeCounted(open);
        return;
    }
    if (countsOneMore(open)) {
        openRecord(DefinitionForm::Entry, open.slot);
    } else {
        closeForm(open);
    }
}

void DefinitionDirector::walkLevelMap(OpenForm& open) {
    const std::optional<JsonText> written = m_shape.nextMapKey();
    if (!written.has_value()) {
        closeCounted(open);
        return;
    }
    if (!countsOneMore(open)) {
        closeForm(open);
        return;
    }
    const std::optional<LevelKey> level = readLevel(*written);
    if (!level.has_value() || !m_shape.takeInOrder()) {
        return;
    }
    const Slot value{.fields = fieldAt(open.slot.fields, open.slot.index).nested.rows,
                     .index = 0,
                     .level = written};
    judge(openLevel(*level), value, m_shape.place());
    takeValue(value);
}

void DefinitionDirector::takeValue(const Slot& slot) {
    const usize refusals = m_shape.refusalCount();
    switch (fieldAt(slot.fields, slot.index).form) {
    case KindFieldForm::PaletteName:
    case KindFieldForm::Name: takeName(slot); return;
    case KindFieldForm::Word: takeWord(slot); return;
    case KindFieldForm::Boolean: takeBoolean(slot); return;
    case KindFieldForm::Integer:
    case KindFieldForm::Decimal: takeNumber(slot); return;
    case KindFieldForm::Position: takePosition(slot); return;
    case KindFieldForm::Record: openRecord(DefinitionForm::Record, slot); return;
    case KindFieldForm::RecordList:
        if (m_shape.beginList()) {
            openForm(DefinitionForm::List, slot, refusals);
        }
        return;
    case KindFieldForm::LevelMap:
        if (m_shape.beginMap(static_cast<usize>(fieldAt(slot.fields, slot.index).high))) {
            openForm(DefinitionForm::LevelMap, slot, refusals);
        }
        return;
    case KindFieldForm::Part: throw CheckedAccessError(AccessFault::Range);
    }
}

void DefinitionDirector::takeName(const Slot& slot) {
    const std::optional<JsonText> name = m_shape.readString();
    if (!name.has_value()) {
        return;
    }
    const usize place = m_shape.place();
    if (!isWellFormedName(
            WrittenText(m_text.slice((*name).place, (*name).length), (*name).characters))) {
        refuseField(keyOf(slot), place, AddonWord::Name);
        return;
    }
    m_word.clear();
    appendCharacters(m_word, JsonTextIterator(m_text, *name));
    judge(m_builder.takeName(memberAt(slot, place), m_word), slot, place);
}

void DefinitionDirector::takeWord(const Slot& slot) {
    const std::optional<JsonText> text = m_shape.readString();
    if (!text.has_value()) {
        return;
    }
    const usize place = m_shape.place();
    usize index = 0;
    for (const std::string_view word : fieldAt(slot.fields, slot.index).words) {
        if (spells(JsonTextIterator(m_text, *text), word)) {
            judge(m_builder.takeWord(memberAt(slot, place), index), slot, place);
            return;
        }
        ++index;
    }
    refuseField(keyOf(slot), place, AddonWord::Word);
}

void DefinitionDirector::takeBoolean(const Slot& slot) {
    const std::optional<bool> truth = m_shape.readBoolean();
    if (truth.has_value()) {
        const usize place = m_shape.place();
        judge(m_builder.takeNumber(memberAt(slot, place), *truth ? 1 : 0), slot, place);
    }
}

void DefinitionDirector::takeNumber(const Slot& slot) {
    const KindField& field = fieldAt(slot.fields, slot.index);
    const std::optional<s64> number =
        field.form == KindFieldForm::Integer ? m_shape.readInteger() : m_shape.readDecimal();
    if (!number.has_value()) {
        return;
    }
    const usize place = m_shape.place();
    if (!isWithin(field, *number)) {
        refuseField(keyOf(slot), place, field.boundsReason);
        return;
    }
    judge(m_builder.takeNumber(memberAt(slot, place), *number), slot, place);
}

void DefinitionDirector::takePosition(const Slot& slot) {
    if (!m_shape.beginList()) {
        return;
    }
    const KindField& field = fieldAt(slot.fields, slot.index);
    const usize opening = m_shape.place();
    DefinitionPosition position{};
    usize found = 0;
    while (m_shape.nextElement()) {
        ++found;
        if (found > position.size()) {
            break;
        }
        const std::optional<s64> number = m_shape.readDecimal();
        if (!number.has_value()) {
            return;
        }
        if (!isWithin(field, *number)) {
            refuseField(keyOf(slot), opening, field.boundsReason);
            return;
        }
        position.at(found - 1) = *number;
    }
    if (found != position.size()) {
        refuseCount(opening, found, position.size());
    }
    if (!m_shape.refusal().has_value()) {
        judge(m_builder.takePosition(memberAt(slot, opening), position), slot, opening);
    }
}

void DefinitionDirector::openRecord(DefinitionForm form, const Slot& slot) {
    const usize refusals = m_shape.refusalCount();
    std::vector<JsonKeyRow>& rows = m_rows.at(m_depth);
    rows.clear();
    if (form == DefinitionForm::Document) {
        rows.push_back(JsonKeyRow{.key = kFormatKey, .required = true});
    }
    for (const KindField& field : fieldAt(slot.fields, slot.index).nested.rows) {
        rows.push_back(JsonKeyRow::of(field));
    }
    if (m_shape.beginRecord(JsonRecordShape{.rows = rows,
                                            .record = AddonWord::Definition,
                                            .isKnownLater = form == DefinitionForm::Document})) {
        openForm(form, slot, refusals);
    }
}

void DefinitionDirector::openForm(DefinitionForm form, const Slot& slot, usize refusals) {
    const usize opening = m_shape.place();
    if (form == DefinitionForm::Document) {
        takeFormat();
        if (m_shape.refusal().has_value()) {
            m_shape.giveUp();
            return;
        }
        m_shape.extendRecord(m_rows.at(0));
    }
    judge(m_builder.open(form, memberAt(slot, opening)), slot, opening);
    if (m_shape.refusal().has_value()) {
        if (form == DefinitionForm::Document) {
            m_shape.giveUp();
        }
        return;
    }
    m_open.at(m_depth) =
        OpenForm{.form = form, .slot = slot, .opening = opening, .refusals = refusals};
    ++m_depth;
}

bool DefinitionDirector::countsOneMore(OpenForm& open) {
    ++open.found;
    const s64 most = fieldAt(open.slot.fields, open.slot.index).high;
    if (std::cmp_greater(open.found, most)) {
        refuseCount(open.opening, open.found, static_cast<u64>(most));
        return false;
    }
    return true;
}

void DefinitionDirector::closeCounted(const OpenForm& open) {
    const KindField& field = fieldAt(open.slot.fields, open.slot.index);
    const bool mustHoldSome = field.low > 0 || field.emptyMark == EmptyMark::IsRefused;
    if (open.found == 0 && mustHoldSome) {
        refuseField(keyOf(open.slot), open.opening, AddonWord::Empty);
    } else if (std::cmp_less(open.found, field.low)) {
        refuseCount(open.opening, open.found, static_cast<u64>(field.low));
    }
    closeForm(open);
}

void DefinitionDirector::closeForm(const OpenForm& open) {
    if (m_shape.refusal().has_value() && !m_shape.readsSource()) {
        return;
    }
    const DefinitionMember member{.index = open.slot.index,
                                  .place = open.opening,
                                  .field = fieldAt(open.slot.fields, open.slot.index)};
    const std::optional<DefinitionFault> fault = m_builder.close(open.form, member);
    if (m_shape.refusalCount() == open.refusals) {
        judge(fault, open.slot, open.opening);
    }
    --m_depth;
}

PackageRefusal DefinitionDirector::inTheDefinition(PackageRefusal refusal) const {
    refusal.stage = IntakeStage::S5;
    refusal.part = std::string(m_rules.partName);
    return refusal;
}

std::optional<LevelKey> DefinitionDirector::readLevel(const JsonText& written) {
    const LevelKeyRuling ruling = judgeLevelKey(m_text, written, m_level.sources, m_rules.sources);
    if (!ruling.fault.has_value()) {
        return ruling.key;
    }
    const RefusalValue key = quotedText(JsonTextIterator(m_text, written));
    switch ((*ruling.fault).rule) {
    case ReferenceRule::Spelling: refuseField(key, m_shape.place(), AddonWord::LevelKey); break;
    case ReferenceRule::Source: refuseField(key, m_shape.place(), AddonWord::Source); break;
    case ReferenceRule::Expansion:
        m_shape.refuse(PackageRefusal{
            .code = AddonCode::ExpansionUndeclared,
            .place = m_shape.place(),
            .values = {key, quotedText(JsonTextIterator(m_text, ruling.key.source))}});
        break;
    }
    return std::nullopt;
}

std::optional<DefinitionFault> DefinitionDirector::openLevel(const LevelKey& level) {
    m_source.clear();
    appendCharacters(m_source, JsonTextIterator(m_text, level.source));
    m_word.clear();
    appendCharacters(m_word, JsonTextIterator(m_text, level.level));
    return m_builder.openLevel(DefinitionLevel{.source = m_source, .name = m_word});
}

DefinitionMember DefinitionDirector::memberAt(const Slot& slot, usize place) {
    if (m_depth > 0) {
        OpenForm& holder = m_open.at(m_depth - 1);
        if (holdsFields(holder.form)) {
            holder.places.at(slot.index) = place;
        }
    }
    return DefinitionMember{
        .index = slot.index, .place = place, .field = fieldAt(slot.fields, slot.index)};
}

void DefinitionDirector::judge(const std::optional<DefinitionFault>& fault, const Slot& slot,
                               usize place) {
    if (!fault.has_value()) {
        return;
    }
    const std::optional<usize> field = (*fault).field;
    if (!field.has_value()) {
        refuseField(keyOf(slot), place, (*fault).reason);
        return;
    }
    demand(m_depth > 0);
    const OpenForm& holder = m_open.at(m_depth - 1);
    demand(holdsFields(holder.form));
    const std::optional<usize> given = holder.places.at(*field);
    const KindField& named =
        fieldAt(fieldAt(holder.slot.fields, holder.slot.index).nested.rows, *field);
    refuseField(RefusalValue::ofText(named.key), given.has_value() ? *given : m_shape.place(),
                (*fault).reason);
}

void DefinitionDirector::refuseField(const RefusalValue& key, usize place, AddonWord reason) {
    m_shape.refuse(PackageRefusal{
        .code = AddonCode::DefinitionField,
        .place = place,
        .values = {RefusalValue::ofInteger(place), key, RefusalValue::ofWord(reason)}});
}

void DefinitionDirector::refuseCount(usize opening, usize found, u64 limit) {
    m_shape.refuse(
        PackageRefusal{.code = AddonCode::DefinitionCount,
                       .place = opening,
                       .values = {RefusalValue::ofInteger(found), RefusalValue::ofInteger(limit)}});
}

RefusalValue DefinitionDirector::keyOf(const Slot& slot) const {
    return slot.level.has_value() ? quotedText(JsonTextIterator(m_text, *slot.level))
                                  : RefusalValue::ofText(fieldAt(slot.fields, slot.index).key);
}

} // namespace gdl
