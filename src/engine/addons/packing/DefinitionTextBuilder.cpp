#include "engine/addons/packing/DefinitionTextBuilder.h"

#include <format>

#include "engine/addons/package/ManifestKeyFlyweight.h"

namespace gdl {

DefinitionTextBuilder::DefinitionTextBuilder(DefinitionBuilder& subject, u16 format) noexcept
    : m_subject(subject), m_format(format) {}

std::optional<DefinitionFault> DefinitionTextBuilder::open(DefinitionForm form,
                                                           const DefinitionMember& member) {
    switch (form) {
    case DefinitionForm::Document:
        m_json.beginObject();
        m_json.addKey(ManifestKeyFlyweight::spelling(ManifestKey::Format));
        m_json.addInteger(m_format);
        break;
    case DefinitionForm::Entry: m_json.beginObject(); break;
    case DefinitionForm::List:
        addKeyOf(member);
        m_json.beginArray();
        break;
    case DefinitionForm::Record:
    case DefinitionForm::LevelMap:
        addKeyOf(member);
        m_json.beginObject();
        break;
    }
    return m_subject.open(form, member);
}

std::optional<DefinitionFault> DefinitionTextBuilder::openLevel(const DefinitionLevel& level) {
    m_json.addKey(std::format("{}:{}", level.source, level.name));
    m_isValueOfALevel = true;
    return m_subject.openLevel(level);
}

std::optional<DefinitionFault> DefinitionTextBuilder::takeNumber(const DefinitionMember& member,
                                                                 s64 number) {
    addKeyOf(member);
    switch (member.field.form) {
    case KindFieldForm::Boolean: m_json.addBoolean(number != 0); break;
    case KindFieldForm::Decimal: m_json.addDecimal(number); break;
    default: m_json.addInteger(number);
    }
    return m_subject.takeNumber(member, number);
}

std::optional<DefinitionFault>
DefinitionTextBuilder::takePosition(const DefinitionMember& member,
                                    const DefinitionPosition& position) {
    addKeyOf(member);
    m_json.beginArray();
    for (const s64 coordinate : position) {
        m_json.addDecimal(coordinate);
    }
    m_json.endArray();
    return m_subject.takePosition(member, position);
}

std::optional<DefinitionFault> DefinitionTextBuilder::takeWord(const DefinitionMember& member,
                                                               usize word) {
    addKeyOf(member);
    m_json.addString(member.field.words[word]);
    return m_subject.takeWord(member, word);
}

std::optional<DefinitionFault> DefinitionTextBuilder::takeName(const DefinitionMember& member,
                                                               std::string_view name) {
    addKeyOf(member);
    m_json.addString(name);
    return m_subject.takeName(member, name);
}

std::optional<DefinitionFault> DefinitionTextBuilder::close(DefinitionForm form,
                                                            const DefinitionMember& member) {
    if (form == DefinitionForm::List) {
        m_json.endArray();
    } else {
        m_json.endObject();
    }
    return m_subject.close(form, member);
}

SaveEffect DefinitionTextBuilder::saveEffect() const {
    return m_subject.saveEffect();
}

const std::string& DefinitionTextBuilder::text() const noexcept {
    return m_json.text();
}

void DefinitionTextBuilder::addKeyOf(const DefinitionMember& member) {
    if (!m_isValueOfALevel) {
        m_json.addKey(member.field.key);
    }
    m_isValueOfALevel = false;
}

} // namespace gdl
