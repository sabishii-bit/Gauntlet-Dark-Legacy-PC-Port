#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct SourcePart {
    std::string name;
    std::string entry{kNoText};
    u64 place = 0;
    SourcePosition position{};

    bool operator==(const SourcePart& other) const = default;
};

struct SourceManifest {
    PackageManifest manifest;
    std::vector<SourcePart> parts;
    std::vector<std::string> alsoNamed;

    bool keepsItsLimits() const;
};

class SourcePartBuilder {
public:
    explicit SourcePartBuilder(const CheckedBytesProxy& text);

    std::optional<usize> take(JsonShapeDecorator& shape, const JsonText& entry,
                              const JsonText& name);
    void noteStringsOfTheElement(const JsonShapeDecorator& shape);

    const PackagePartTable& table() const noexcept;
    void give(SourceManifest& manifest);

private:
    CheckedBytesProxy m_text;
    PackagePartTable m_table;
    std::vector<SourcePart> m_parts;
    std::vector<std::string> m_alsoNamed;
};

} // namespace gdl
