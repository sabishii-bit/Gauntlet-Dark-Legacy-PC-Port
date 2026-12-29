#pragma once

#include <optional>
#include <span>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::test {

struct JsonStretch {
    usize begin = 0;
    usize end = 0;

    usize size() const noexcept { return end - begin; }

    bool operator==(const JsonStretch& other) const = default;
};

struct JsonLandmarks {
    std::vector<JsonStretch> keys;
    std::vector<JsonStretch> strings;
    std::vector<JsonStretch> numbers;
    std::vector<std::vector<JsonStretch>> objects;

    bool operator==(const JsonLandmarks& other) const = default;
};

class JsonLandmarkBuilder {
public:
    explicit JsonLandmarkBuilder(std::span<const u8> text) noexcept : m_text(text) {}

    JsonLandmarks build();

private:
    struct OpenBracket {
        std::optional<usize> object;
        std::optional<usize> memberBegin;
    };

    void takeString();
    void takeNumber();
    void openObject();
    void openArray();
    void endMember();
    void close();
    bool stands(char character) const;

    std::span<const u8> m_text;
    usize m_place = 0;
    std::vector<OpenBracket> m_open;
    JsonLandmarks m_landmarks;
};

} // namespace gdl::test
