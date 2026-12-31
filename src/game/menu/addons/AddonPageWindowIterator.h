#pragma once

#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/core/Types.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageLayout.h"

namespace gdl::game {

class AddonPageWindowIterator {
public:
    void take(std::span<const AddonPageRow> rows, usize inView);
    bool step(s32 rows);
    bool dragTo(f32 y);
    usize first() const noexcept { return m_first; }
    usize shown() const noexcept;
    std::optional<AddonPageBar> bar() const;

private:
    usize lastFirst() const noexcept;
    bool moveTo(s64 first) noexcept;

    std::vector<std::string> m_addons;
    usize m_inView = 0;
    usize m_first = 0;
};

} // namespace gdl::game
