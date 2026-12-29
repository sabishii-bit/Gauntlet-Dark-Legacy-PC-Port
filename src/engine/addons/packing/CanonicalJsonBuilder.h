#pragma once

#include <string>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl {

class CanonicalJsonBuilder {
public:
    void beginObject();
    void endObject();
    void beginArray();
    void endArray();

    void addKey(std::string_view characters);
    void addString(std::string_view characters);
    void addInteger(s64 value);
    void addDecimal(s64 scaledValue);
    void addBoolean(bool value);

    const std::string& text() const noexcept;

private:
    void beginItem();
    void appendQuoted(std::string_view characters);

    std::string m_text;
};

} // namespace gdl
