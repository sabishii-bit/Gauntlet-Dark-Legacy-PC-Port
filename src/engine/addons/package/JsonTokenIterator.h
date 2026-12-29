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

class JsonTokenIterator {
public:
    static JsonTokenIterator overPackageText(const CheckedBytesProxy& text);

    bool beginObject();
    std::optional<JsonText> nextKey();
    bool beginArray();
    bool nextElement();
    std::optional<JsonText> readString();
    std::optional<s64> readInteger();
    std::optional<s64> readDecimal();
    std::optional<bool> readBoolean();
    bool endDocument();

    usize place() const noexcept;
    const std::optional<PackageRefusal>& refusal() const noexcept;

private:
    struct Level {
        bool holdsKeys = false;
        bool begun = false;
        JsonText key;
    };

    explicit JsonTokenIterator(const CheckedBytesProxy& text) noexcept;

    std::optional<u8> current() const;
    std::optional<u8> advance();

    bool valueStands();
    bool takeValue(AddonWord expected);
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
