#pragma once

#include <array>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/JsonTokenIterator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct JsonKeyRow {
    std::string_view key;
    bool required = false;
    u16 firstLevel = 0;
    EmptyMark emptyMark = EmptyMark::NotOptional;

    static JsonKeyRow of(const KindField& field) noexcept;
};

struct JsonRecordShape {
    std::span<const JsonKeyRow> rows;
    AddonWord record = AddonWord::Manifest;
    std::span<const std::string_view> reservedKeys = kNoWords;
};

class JsonShapeDecorator {
public:
    static constexpr usize kMostRows = 32;

    static JsonShapeDecorator overPackageText(const CheckedBytesProxy& text);

    void declareLevel(u16 level) noexcept;

    bool beginRecord(const JsonRecordShape& shape);
    void extendRecord(std::span<const JsonKeyRow> rows);
    bool nextMemberIs(std::string_view key);
    std::optional<usize> nextMember();
    bool beginMap(usize mostKeys);
    std::optional<JsonText> nextMapKey();
    bool beginList();
    bool beginSet();
    bool nextElement();
    bool takeInOrder();
    std::optional<JsonText> readString();
    std::optional<s64> readInteger();
    std::optional<s64> readDecimal();
    std::optional<bool> readBoolean();
    bool endDocument();

    void refuse(PackageRefusal refused);

    usize place() const noexcept;
    const std::optional<PackageRefusal>& refusal() const noexcept;

private:
    enum class Form : u8 { Document, Record, Map, List, Set };

    struct Level {
        Form form = Form::Document;
        JsonRecordShape shape;
        std::array<bool, kMostRows> seen{};
        usize furthest = 0;
        JsonKeyRow member;
        usize mostKeys = 0;
        std::vector<JsonText> keys;
        std::optional<JsonText> previous;
        bool begun = false;
        usize opening = 0;
    };

    explicit JsonShapeDecorator(const CheckedBytesProxy& text);

    bool goesOnAtAKey() const;
    bool goesOn() const;
    bool goesOnOutsideSets() const;
    Level& openLevel(Form form);
    void closeLevel();
    void closeRecord();

    std::optional<usize> judgeKey(const JsonText& key);
    bool standsInTurn(const Level& level, usize index, const JsonKeyRow& row, const JsonText& key);
    bool isAboveTheLevel(const JsonKeyRow& row) const noexcept;
    std::optional<JsonKeyRow> firstUnread(const Level& level, usize end) const;

    void refuseKey(AddonCode code, const JsonText& key);
    void refuseUnknown(const JsonRecordShape& shape, const JsonText& key);
    void refuseLevel(const JsonRecordShape& shape, const JsonKeyRow& row, const JsonText& key);
    void refuseMissing(const JsonRecordShape& shape, const JsonKeyRow& row);
    void refuseDefinitionKey(const RefusalValue& key, AddonWord reason);

    CheckedBytesProxy m_text;
    JsonTokenIterator m_tokens;
    u16 m_level = std::numeric_limits<u16>::max();
    std::array<Level, PackageLimits::kDeepestJson + 1> m_levels{};
    usize m_depth = 0;
    std::optional<JsonText> m_unordered;
    std::optional<JsonText> m_nextKey;
    bool m_nextKeyIsKnown = false;
    bool m_emptyUnanswered = false;
    std::optional<PackageRefusal> m_refusal;
};

} // namespace gdl
