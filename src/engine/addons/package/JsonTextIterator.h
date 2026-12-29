#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct JsonText {
    u32 place = 0;
    u32 length = 0;
    u16 characters = 0;

    bool operator==(const JsonText& other) const = default;
};

class JsonTextIterator {
public:
    JsonTextIterator(const CheckedBytesProxy& document, const JsonText& text);

    std::optional<u8> next();

private:
    CheckedBytesProxy m_written;
    usize m_at = 0;
};

bool spells(JsonTextIterator text, std::string_view word);
bool comesBefore(JsonTextIterator left, JsonTextIterator right);
bool isSame(const JsonTextIterator& text, const JsonTextIterator& other);
void appendCharacters(std::string& out, JsonTextIterator text);
RefusalValue quotedText(JsonTextIterator text);

} // namespace gdl
