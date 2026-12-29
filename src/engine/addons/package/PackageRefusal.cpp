#include "engine/addons/package/PackageRefusal.h"

#include <limits>

namespace gdl {

RefusalValue RefusalValue::ofInteger(u64 value) {
    constexpr s64 kMost = std::numeric_limits<s64>::max();
    const s64 integer = value < static_cast<u64>(kMost) ? static_cast<s64>(value) : kMost;
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = integer};
}

RefusalValue RefusalValue::ofWord(AddonWord word) {
    return RefusalValue{.form = RefusalValueForm::Word, .word = word};
}

RefusalValue RefusalValue::ofText(std::string_view text) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = std::string(text)};
}

} // namespace gdl
