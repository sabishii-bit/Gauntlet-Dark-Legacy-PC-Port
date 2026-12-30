#pragma once

#include <string>
#include <string_view>
#include <utility>

namespace gdl {

class FileNameTextAdapter;

class EscapedText {
public:
    static EscapedText ofNoFile() { return EscapedText(std::string(kNoFile)); }

    const std::string& text() const noexcept { return m_text; }

    bool operator==(const EscapedText& other) const = default;

private:
    friend class FileNameTextAdapter;

    static constexpr std::string_view kNoFile = "-";

    explicit EscapedText(std::string escaped) noexcept : m_text(std::move(escaped)) {}

    std::string m_text;
};

} // namespace gdl
