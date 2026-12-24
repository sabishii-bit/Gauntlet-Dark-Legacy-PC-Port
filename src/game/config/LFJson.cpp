#include "game/config/LFJson.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/core/Types.h"

namespace gdl::game::lf {
namespace {
using Json = nlohmann::json;
constexpr usize kMaxString = 8192;
constexpr usize kMaxValues = 1'048'576;
constexpr usize kMaxDepth = 16;

// nlohmann accepts a leading BOM and treats a raw NUL as end of input. Exclude both and
// bound token work before the lexer converts a number or unescapes a large string.
bool boundedTokens(std::span<const u8> bytes) {
    constexpr std::array<u8, 3> kBom{0xEF, 0xBB, 0xBF};
    if (bytes.empty() || (bytes.size() >= kBom.size() &&
                          std::ranges::equal(bytes.first(kBom.size()), kBom))) {
        return false;
    }
    bool quoted = false;
    bool escaped = false;
    usize length = 0;
    for (const u8 ch : bytes) {
        if (ch == 0) {
            return false;
        }
        if (quoted) {
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                quoted = false;
                length = 0;
                continue;
            }
            if (++length > 6 * kMaxString) {
                return false;
            }
        } else if (ch == '"') {
            quoted = true;
            length = 0;
        } else if ((ch >= '0' && ch <= '9') || ch == '-' || ch == '+' || ch == '.' ||
                   ch == 'e' || ch == 'E') {
            if (++length > 64) {
                return false;
            }
        } else {
            length = 0;
        }
    }
    return !quoted;
}

/** A SAX consumer can halt immediately. A DOM filter would still descend into rejected
 * subtrees, and an ordinary DOM would have already merged duplicate decoded keys. */
class DocumentReader : public nlohmann::json_sax<Json> {
public:
    Json root;

    bool null() override { return put(nullptr) != nullptr; }
    bool boolean(bool value) override { return put(value) != nullptr; }
    bool number_integer(number_integer_t value) override { return put(value) != nullptr; }
    bool number_unsigned(number_unsigned_t value) override { return put(value) != nullptr; }
    bool number_float(number_float_t value, const string_t& /*s*/) override {
        return std::isfinite(value) && put(value) != nullptr;
    }
    bool string(string_t& value) override {
        return value.size() <= kMaxString && put(std::move(value)) != nullptr;
    }
    bool binary(binary_t& /*val*/) override { return false; }
    bool start_object(usize /*elements*/) override { return open(Json::object()); }
    bool start_array(usize /*elements*/) override { return open(Json::array()); }
    bool end_object() override { return close(); }
    bool end_array() override { return close(); }
    bool key(string_t& name) override {
        if (name.size() > kMaxString || m_stack[m_depth - 1]->contains(name)) {
            return false;
        }
        m_key = std::move(name);
        return true;
    }
    bool parse_error(usize /*position*/, const std::string& /*last_token*/, const Json::exception& /*ex*/) override { return false; }

private:
    Json* put(Json value) {
        if (++m_count > kMaxValues) {
            return nullptr;
        }
        if (m_depth == 0) {
            root = std::move(value);
            return &root;
        }
        Json& parent = *m_stack[m_depth - 1];
        if (parent.is_array()) {
            parent.push_back(std::move(value));
            return &parent.back();
        }
        Json& field = parent[m_key];
        field = std::move(value);
        return &field;
    }

    bool open(Json container) {
        if (m_depth == kMaxDepth) {
            return false;
        }
        Json* node = put(std::move(container));
        if (node == nullptr) {
            return false;
        }
        m_stack[m_depth++] = node;
        return true;
    }

    bool close() {
        --m_depth;
        return true;
    }

    std::array<Json*, kMaxDepth> m_stack{};
    usize m_depth = 0;
    usize m_count = 0;
    std::string m_key;
};

bool blank(u32 ch) {
    return ch == 0x20 || ch == 0xA0 || ch == 0x1680 || (ch >= 0x2000 && ch <= 0x200A) ||
           ch == 0x2028 || ch == 0x2029 || ch == 0x202F || ch == 0x205F || ch == 0x3000;
}
}

std::optional<Json> document(std::span<const u8> bytes) {
    DocumentReader reader;
    if (!boundedTokens(bytes) || !Json::sax_parse(bytes.begin(), bytes.end(), &reader) ||
        !reader.root.is_object()) {
        return std::nullopt;
    }
    return std::move(reader.root);
}

bool validId(std::string_view value) {
    if (value.size() != 36) {
        return false;
    }
    bool nonzero = false;
    for (usize i = 0; i < value.size(); ++i) {
        const char ch = value[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (ch != '-') {
                return false;
            }
        } else if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')) {
            nonzero |= ch != '0';
        } else {
            return false;
        }
    }
    return nonzero;
}

bool displayText(std::string_view value, usize limit, bool required, bool multiline) {
    // The JSON lexer already verified scalar UTF-8. Count code points, not bytes or UTF-16 units.
    usize count = 0;
    bool visible = false;
    for (usize i = 0; i < value.size();) {
        const auto first = static_cast<u8>(value[i++]);
        u32 scalar = first;
        if (first >= 0x80) {
            const usize extra = first < 0xE0 ? 1 : (first < 0xF0 ? 2 : 3);
            if (extra > value.size() - i) {
                return false;
            }
            scalar &= 0x3FU >> extra;
            for (usize j = 0; j < extra; ++j) {
                scalar = (scalar << 6U) | (static_cast<u8>(value[i++]) & 0x3FU);
            }
        }
        if (++count > limit || (scalar < 32 && (!multiline || scalar != '\n')) ||
            (scalar >= 0x7F && scalar <= 0x9F)) {
            return false;
        }
        visible |= !blank(scalar);
    }
    return !required || visible;
}

}
