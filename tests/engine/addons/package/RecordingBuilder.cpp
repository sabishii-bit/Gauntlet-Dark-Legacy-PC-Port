#include "engine/addons/package/RecordingBuilder.h"

#include <utility>

namespace gdl::test {

namespace {

std::string spellingOf(DefinitionForm form) {
    switch (form) {
    case DefinitionForm::Document: return "document";
    case DefinitionForm::Record: return "record";
    case DefinitionForm::List: return "list";
    case DefinitionForm::Entry: return "entry";
    case DefinitionForm::LevelMap: return "levels";
    }
    return "nothing";
}

std::string shown(const DefinitionMember& member) {
    return std::to_string(member.index) + ":" + std::string(member.field.key) + "@" +
           std::to_string(member.place);
}

} // namespace

RecordingBuilder::RecordingBuilder(std::string call, DefinitionFault fault)
    : m_call(std::move(call)), m_fault(fault) {}

std::optional<DefinitionFault> RecordingBuilder::open(DefinitionForm form,
                                                      const DefinitionMember& member) {
    return note("open " + spellingOf(form) + " " + shown(member));
}

std::optional<DefinitionFault> RecordingBuilder::openLevel(const DefinitionLevel& level) {
    return note("level " + std::string(level.source) + " " + std::string(level.name));
}

std::optional<DefinitionFault> RecordingBuilder::takeNumber(const DefinitionMember& member,
                                                            s64 number) {
    return note(shown(member) + " = " + std::to_string(number));
}

std::optional<DefinitionFault> RecordingBuilder::takePosition(const DefinitionMember& member,
                                                              const DefinitionPosition& position) {
    return note(shown(member) + " = " + std::to_string(position.at(0)) + " " +
                std::to_string(position.at(1)) + " " + std::to_string(position.at(2)));
}

std::optional<DefinitionFault> RecordingBuilder::takeWord(const DefinitionMember& member,
                                                          usize word) {
    return note(shown(member) + " = word " + std::to_string(word));
}

std::optional<DefinitionFault> RecordingBuilder::takeName(const DefinitionMember& member,
                                                          std::string_view name) {
    return note(shown(member) + " = " + std::string(name));
}

std::optional<DefinitionFault> RecordingBuilder::close(DefinitionForm form,
                                                       const DefinitionMember& member) {
    return note("close " + spellingOf(form) + " " + shown(member));
}

SaveEffect RecordingBuilder::saveEffect() const {
    return effect;
}

std::optional<DefinitionFault> RecordingBuilder::note(const std::string& call) {
    calls.push_back(call);
    return m_fault.has_value() && call.starts_with(m_call) ? m_fault : std::nullopt;
}

} // namespace gdl::test
