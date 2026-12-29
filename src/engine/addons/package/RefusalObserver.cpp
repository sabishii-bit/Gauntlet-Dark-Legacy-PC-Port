#include "engine/addons/package/RefusalObserver.h"

#include <utility>

namespace gdl {

RefusalObserver RefusalObserver::stoppingAtTheFirst() {
    return RefusalObserver(false);
}

RefusalObserver RefusalObserver::keepingAll() {
    return RefusalObserver(true);
}

RefusalObserver::RefusalObserver(bool keepsAll) noexcept : m_keepsAll(keepsAll) {}

bool RefusalObserver::observe(PackageRefusal refusal) {
    if (goesOn()) {
        m_refusals.push_back(std::move(refusal));
    }
    return goesOn();
}

bool RefusalObserver::goesOn() const noexcept {
    return m_keepsAll || m_refusals.empty();
}

const std::vector<PackageRefusal>& RefusalObserver::refusals() const noexcept {
    return m_refusals;
}

} // namespace gdl
