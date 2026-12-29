#include "SampleTextFlyweight.h"

#include <stdexcept>

#include "engine/core/Types.h"

namespace gdl::test {

std::string SampleTextFlyweight::changed(std::string_view text, std::string_view sound,
                                         std::string_view hostile) {
    const usize at = text.find(sound);
    if (at == std::string_view::npos) {
        throw std::logic_error("a recipe changes a text that is not there");
    }
    return std::string(text).replace(at, sound.size(), hostile);
}

} // namespace gdl::test
