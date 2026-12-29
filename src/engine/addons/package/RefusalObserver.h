#pragma once

#include <vector>

#include "engine/addons/package/PackageRefusal.h"

namespace gdl {

class RefusalObserver {
public:
    static RefusalObserver stoppingAtTheFirst();
    static RefusalObserver keepingAll();

    bool observe(PackageRefusal refusal);

    bool goesOn() const noexcept;
    const std::vector<PackageRefusal>& refusals() const noexcept;

private:
    explicit RefusalObserver(bool keepsAll) noexcept;

    bool m_keepsAll;
    std::vector<PackageRefusal> m_refusals;
};

} // namespace gdl
