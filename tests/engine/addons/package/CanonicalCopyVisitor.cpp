#include "engine/addons/package/CanonicalCopyVisitor.h"

#include <utility>

namespace gdl::test {

namespace {

constexpr usize kMostMapKeys = 64;

} // namespace

SpecimenValue SpecimenValue::of(SpecimenForm form) {
    return SpecimenValue{.form = form, .rows = {}, .inner = {}};
}

SpecimenValue SpecimenValue::holding(SpecimenForm form, SpecimenValue item) {
    SpecimenValue value = of(form);
    value.inner.push_back(std::move(item));
    return value;
}

SpecimenValue SpecimenValue::withMembers(const std::vector<SpecimenMember>& members,
                                         AddonWord record) {
    SpecimenValue value = of(SpecimenForm::Record);
    value.record = record;
    for (const SpecimenMember& member : members) {
        value.rows.push_back(member.row);
        value.inner.push_back(member.value);
    }
    return value;
}

CanonicalCopyVisitor::CanonicalCopyVisitor(const CheckedBytesProxy& document)
    : CanonicalCopyVisitor(document, JsonShapeDecorator::overPackageText(document)) {}

CanonicalCopyVisitor CanonicalCopyVisitor::overSourceText(const CheckedBytesProxy& document) {
    return {document, JsonShapeDecorator::overSourceText(document)};
}

CanonicalCopyVisitor::CanonicalCopyVisitor(const CheckedBytesProxy& document,
                                           JsonShapeDecorator shape)
    : m_document(document), m_shape(std::move(shape)) {}

std::optional<PackageRefusal> CanonicalCopyVisitor::visit(const SpecimenValue& document) {
    visitValue(document);
    m_shape.endDocument();
    return m_shape.refusal();
}

SourceFindings CanonicalCopyVisitor::takeFindings() {
    return m_shape.takeFindings();
}

const std::string& CanonicalCopyVisitor::copy() const noexcept {
    return m_copy.text();
}

usize CanonicalCopyVisitor::members() const noexcept {
    return m_members;
}

void CanonicalCopyVisitor::visitValue(const SpecimenValue& value) {
    switch (value.form) {
    case SpecimenForm::Record: visitRecord(value); return;
    case SpecimenForm::Map: visitMap(value.inner.front()); return;
    case SpecimenForm::List: visitItems(value.inner.front(), false); return;
    case SpecimenForm::Set: visitItems(value.inner.front(), true); return;
    case SpecimenForm::String:
        if (const std::optional<JsonText> text = m_shape.readString()) {
            m_copy.addString(charactersOf(*text));
        }
        return;
    case SpecimenForm::Integer:
        if (const std::optional<s64> integer = m_shape.readInteger()) {
            m_copy.addInteger(*integer);
        }
        return;
    case SpecimenForm::Decimal:
        if (const std::optional<s64> decimal = m_shape.readDecimal()) {
            m_copy.addDecimal(*decimal);
        }
        return;
    case SpecimenForm::Boolean:
        if (const std::optional<bool> boolean = m_shape.readBoolean()) {
            m_copy.addBoolean(*boolean);
        }
        return;
    }
}

void CanonicalCopyVisitor::visitRecord(const SpecimenValue& value) {
    if (!m_shape.beginRecord(JsonRecordShape{.rows = value.rows, .record = value.record})) {
        return;
    }
    m_copy.beginObject();
    while (const std::optional<usize> member = m_shape.nextMember()) {
        ++m_members;
        m_copy.addKey(value.rows.at(*member).key);
        visitValue(value.inner.at(*member));
    }
    m_copy.endObject();
}

void CanonicalCopyVisitor::visitMap(const SpecimenValue& item) {
    if (!m_shape.beginMap(kMostMapKeys)) {
        return;
    }
    m_copy.beginObject();
    while (const std::optional<JsonText> key = m_shape.nextMapKey()) {
        m_shape.takeInOrder();
        m_copy.addKey(charactersOf(*key));
        visitValue(item);
    }
    m_copy.endObject();
}

void CanonicalCopyVisitor::visitItems(const SpecimenValue& item, bool isSet) {
    if (!(isSet ? m_shape.beginSet() : m_shape.beginList())) {
        return;
    }
    m_copy.beginArray();
    while (m_shape.nextElement()) {
        visitValue(item);
        if (isSet) {
            m_shape.takeInOrder();
        }
    }
    m_copy.endArray();
}

std::string CanonicalCopyVisitor::charactersOf(const JsonText& text) const {
    std::string characters;
    appendCharacters(characters, JsonTextIterator(m_document, text));
    return characters;
}

} // namespace gdl::test
