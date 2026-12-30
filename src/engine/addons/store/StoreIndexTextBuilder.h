#pragma once

#include <optional>
#include <string>

#include "engine/addons/store/StoreIndexMemento.h"

namespace gdl {

class StoreIndexTextBuilder {
public:
    static std::optional<std::string> build(const StoreIndexMemento& index);
};

} // namespace gdl
