#include "engine/addons/package/PaletteNameDecorator.h"

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"

namespace gdl {

PaletteNameDecorator::PaletteNameDecorator(DefinitionBuilder& subject,
                                           std::span<const std::string> palette,
                                           std::string_view partName,
                                           RefusalObserver& unknownNames) noexcept
    : m_subject(subject), m_palette(palette), m_partName(partName), m_unknownNames(unknownNames) {}

std::optional<DefinitionFault> PaletteNameDecorator::open(DefinitionForm form,
                                                          const DefinitionMember& member) {
    return m_subject.open(form, member);
}

std::optional<DefinitionFault> PaletteNameDecorator::openLevel(const DefinitionLevel& level) {
    return m_subject.openLevel(level);
}

std::optional<DefinitionFault> PaletteNameDecorator::takeNumber(const DefinitionMember& member,
                                                                s64 number) {
    return m_subject.takeNumber(member, number);
}

std::optional<DefinitionFault>
PaletteNameDecorator::takePosition(const DefinitionMember& member,
                                   const DefinitionPosition& position) {
    return m_subject.takePosition(member, position);
}

std::optional<DefinitionFault> PaletteNameDecorator::takeWord(const DefinitionMember& member,
                                                              usize word) {
    return m_subject.takeWord(member, word);
}

std::optional<DefinitionFault> PaletteNameDecorator::takeName(const DefinitionMember& member,
                                                              std::string_view name) {
    if (member.field.form == KindFieldForm::PaletteName && m_unknownNames.goesOn() &&
        !isInThePalette(name)) {
        m_unknownNames.observe(PackageRefusal{.code = AddonCode::DefinitionPalette,
                                              .stage = IntakeStage::S6,
                                              .part = std::string(m_partName),
                                              .place = member.place,
                                              .values = {RefusalValue::ofText(name)}});
    }
    return m_subject.takeName(member, name);
}

std::optional<DefinitionFault> PaletteNameDecorator::close(DefinitionForm form,
                                                           const DefinitionMember& member) {
    return m_subject.close(form, member);
}

SaveEffect PaletteNameDecorator::saveEffect() const {
    return m_subject.saveEffect();
}

bool PaletteNameDecorator::isInThePalette(std::string_view name) const {
    bool found = false;
    for (const std::string& entry : m_palette) {
        found = found || entry == name;
    }
    return found;
}

} // namespace gdl
