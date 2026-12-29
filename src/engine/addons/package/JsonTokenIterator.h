#pragma once

#include <array>
#include <optional>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct JsonBookmark {
    usize at = 0;
    usize place = 0;
    usize depth = 0;
    JsonText key{};
    bool begun = false;
    bool valueDue = false;

    bool operator==(const JsonBookmark& other) const = default;
};

class JsonTokenIterator {
public:
    static JsonTokenIterator overPackageText(const CheckedBytesProxy& text);
    static JsonTokenIterator overSourceText(const CheckedBytesProxy& text);

    bool beginObject();
    std::optional<JsonText> nextKey();
    bool beginArray();
    bool nextElement();
    std::optional<JsonText> readString();
    std::optional<s64> readInteger();
    std::optional<s64> readDecimal();
    std::optional<bool> readBoolean();
    bool endDocument();

    std::optional<JsonText> nextString(usize depth);
    bool passValue();
    bool holdsNothing(AddonWord form);
    JsonBookmark bookmark() const;
    void returnTo(const JsonBookmark& mark);

    usize place() const noexcept;
    const std::optional<PackageRefusal>& refusal() const noexcept;

private:
    struct Level {
        bool holdsKeys = false;
        bool begun = false;
        JsonText key;
    };

    enum class Layout : u8 { Package, Source };

    JsonTokenIterator(const CheckedBytesProxy& text, Layout layout) noexcept;

    std::optional<u8> current() const;
    std::optional<u8> advance();
    void passWhiteSpace();

    bool valueStands();
    bool takeValue(AddonWord expected);
    std::optional<AddonWord> beginValue();
    std::optional<JsonText> passToken();
    std::optional<AddonWord> scanForm();
    bool openLevel(AddonWord form);
    bool nextItem(u8 closing);

    std::optional<JsonText> scanString();
    std::optional<AddonWord> scanNumber();
    bool scanWhole();
    bool scanFraction();
    std::optional<AddonWord> scanWord();

    void refuse(AddonCode code, usize place, const RefusalValue& first = {},
                const RefusalValue& second = {});
    void refuseBetweenTokens();
    void refuseInsideToken();
    void refuseNumber(AddonWord reason);
    void refuseType(AddonWord expected);

    CheckedBytesProxy m_text;
    Layout m_layout;
    usize m_at = 0;
    usize m_place = 0;
    usize m_depth = 0;
    std::array<Level, PackageLimits::kDeepestJson + 1> m_levels{};
    bool m_valueDue = true;
    s64 m_number = 0;
    bool m_boolean = false;
    std::optional<PackageRefusal> m_refusal;
};

} // namespace gdl
