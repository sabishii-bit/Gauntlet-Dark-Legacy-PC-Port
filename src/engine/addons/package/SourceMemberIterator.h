#pragma once

#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/JsonTokenIterator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

inline constexpr usize kMostRecordRows = 32;

struct JsonKeyRow {
    std::string_view key;
    bool required = false;
    u16 firstLevel = 0;
    EmptyMark emptyMark = EmptyMark::NotOptional;
    bool isMap = false;

    static JsonKeyRow of(const KindField& field) noexcept;
};

struct JsonRecordShape {
    std::span<const JsonKeyRow> rows;
    AddonWord record = AddonWord::Manifest;
    std::span<const std::string_view> reservedKeys = kNoWords;
    bool isKnownLater = false;

    std::optional<usize> rowOf(const JsonTextIterator& key) const;
};

struct SourceMember {
    usize number = 0;
    std::optional<JsonText> text = std::nullopt;
    JsonBookmark value{};
};

class SourceMemberIterator {
public:
    static constexpr usize kMostSetElements = 16;

    SourceMemberIterator() = default;

    static SourceMemberIterator overRecord(const CheckedBytesProxy& text, JsonTokenIterator& tokens,
                                           const JsonRecordShape& shape);
    static SourceMemberIterator overMap(const CheckedBytesProxy& text, JsonTokenIterator& tokens,
                                        usize mostKeys);
    static SourceMemberIterator overSet(const CheckedBytesProxy& text, JsonTokenIterator& tokens);

    std::optional<SourceMember> peek() const;
    std::optional<SourceMember> next();

    const std::vector<SourceMember>& repeats() const noexcept;
    const JsonBookmark& closing() const noexcept;
    bool leavesSomeOut() const noexcept;

private:
    void keepSmallest(const CheckedBytesProxy& text, const SourceMember& member, usize most);
    void settleLast(const CheckedBytesProxy& text);
    bool holdsText(const CheckedBytesProxy& text, const JsonText& sought) const;
    usize placeOf(const CheckedBytesProxy& text, const SourceMember& member, usize end) const;
    void numberInOrder();

    std::vector<SourceMember> m_members;
    std::vector<SourceMember> m_repeats;
    usize m_next = 0;
    JsonBookmark m_closing;
    bool m_leavesSomeOut = false;
};

} // namespace gdl
