#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/CanonicalJsonBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl::test {

enum class SpecimenForm : u8 { Record, Map, List, Set, String, Integer, Decimal, Boolean };

struct SpecimenMember;

struct SpecimenValue {
    SpecimenForm form = SpecimenForm::Integer;
    std::vector<JsonKeyRow> rows;
    std::vector<SpecimenValue> inner;
    AddonWord record = AddonWord::Manifest;

    static SpecimenValue of(SpecimenForm form);
    static SpecimenValue holding(SpecimenForm form, SpecimenValue item);
    static SpecimenValue withMembers(const std::vector<SpecimenMember>& members,
                                     AddonWord record = AddonWord::Manifest);
};

struct SpecimenMember {
    JsonKeyRow row;
    SpecimenValue value;
};

class CanonicalCopyVisitor {
public:
    explicit CanonicalCopyVisitor(const CheckedBytesProxy& document);
    static CanonicalCopyVisitor overSourceText(const CheckedBytesProxy& document);

    std::optional<PackageRefusal> visit(const SpecimenValue& document);
    SourceFindings takeFindings();

    const std::string& copy() const noexcept;
    usize members() const noexcept;

private:
    CanonicalCopyVisitor(const CheckedBytesProxy& document, JsonShapeDecorator shape);

    void visitValue(const SpecimenValue& value);
    void visitRecord(const SpecimenValue& value);
    void visitMap(const SpecimenValue& item);
    void visitItems(const SpecimenValue& item, bool isSet);

    std::string charactersOf(const JsonText& text) const;

    CheckedBytesProxy m_document;
    JsonShapeDecorator m_shape;
    CanonicalJsonBuilder m_copy;
    usize m_members = 0;
};

} // namespace gdl::test
