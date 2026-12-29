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
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SourceMemberIterator.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct SourceFindings {
    std::vector<PackageRefusal> refusals;
    bool complete = true;
};

class JsonShapeDecorator {
public:
    static constexpr usize kMostRows = kMostRecordRows;
    static constexpr usize kMostKeptRefusals = 4'096;

    static JsonShapeDecorator overPackageText(const CheckedBytesProxy& text);
    static JsonShapeDecorator overSourceText(const CheckedBytesProxy& text);

    void declareLevel(u16 level);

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
    bool passOver(usize depth);
    void giveUp();

    usize place() const noexcept;
    usize depth() const noexcept;
    usize elementNumber() const;
    const std::optional<PackageRefusal>& refusal() const noexcept;
    usize refusalCount() const noexcept;

    bool readsSource() const noexcept;
    SourceRank rank() const;
    std::vector<JsonText> stringsOfElement(usize most) const;
    SourceFindings takeFindings();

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
        usize number = 0;
        usize dueRow = 0;
        JsonBookmark opened;
        JsonBookmark element;
    };

    JsonShapeDecorator(const CheckedBytesProxy& text, JsonTokenIterator tokens, bool readsSource);

    bool goesOnAtAKey() const;
    bool goesOn() const;
    bool goesOnOutsideSets() const;
    Level& openLevel(Form form);
    void closeLevel();
    void closeRecord();

    std::optional<usize> judgeKey(const JsonText& key);
    std::optional<usize> knownRow(const JsonRecordShape& shape, const JsonText& key,
                                  const std::array<bool, kMostRows>& seen);
    bool standsInTurn(const Level& level, usize index, const JsonKeyRow& row, const JsonText& key);
    bool isAboveTheLevel(const JsonKeyRow& row) const noexcept;
    std::optional<JsonKeyRow> firstUnread(const Level& level, usize end) const;

    void orderMembers();
    std::optional<usize> nextMemberInOrder();
    void refuseUnreadBefore(usize end);
    void refuseStrays();
    void refuseRepeats();
    std::optional<JsonText> nextKeyInOrder();
    bool nextElementInOrder();
    bool repeatsAKey(const Level& level, const JsonText& key) const;

    void keep(PackageRefusal refused);
    void keepTokenFault();

    void refuseKey(AddonCode code, const JsonText& key);
    void refuseUnknown(const JsonRecordShape& shape, const JsonText& key);
    void refuseLevel(const JsonRecordShape& shape, const JsonKeyRow& row, const JsonText& key);
    void refuseMissing(const JsonRecordShape& shape, const JsonKeyRow& row);
    void refuseDefinitionKey(const RefusalValue& key, AddonWord reason);

    CheckedBytesProxy m_text;
    JsonTokenIterator m_tokens;
    u16 m_level = std::numeric_limits<u16>::max();
    std::array<Level, PackageLimits::kDeepestJson + 1> m_levels{};
    std::array<SourceMemberIterator, PackageLimits::kDeepestJson + 1> m_members{};
    usize m_depth = 0;
    std::optional<JsonText> m_unordered;
    std::optional<JsonText> m_nextKey;
    bool m_nextKeyIsKnown = false;
    bool m_emptyUnanswered = false;
    std::optional<PackageRefusal> m_refusal;
    bool m_readsSource;
    bool m_hasClosed = false;
    bool m_gaveUp = false;
    std::vector<PackageRefusal> m_kept;
};

} // namespace gdl
