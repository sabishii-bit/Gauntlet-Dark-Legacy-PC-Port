#include "game/menu/TitleBackdropSlot.h"

#include <algorithm>
#include <exception>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "engine/core/Log.h"

#include "game/config/GameConfig.h"

namespace gdl::game {

void TitleBackdropSlot::open(TitleBackdrops* backdrops, std::string_view id, RenderDevice& device) {
    std::string asked{id}; // `id` may name a backdrop about to be let go
    close();
    m_backdrops = backdrops;
    m_id = std::move(asked);
    m_backdrop = openAsked(device);
}

bool TitleBackdropSlot::unsettled(std::string_view id) const {
    return id != m_id || m_retired != nullptr;
}

void TitleBackdropSlot::settle(std::string_view id, RenderDevice& device) {
    std::string asked{id};
    m_retired.reset();
    if (asked != m_id) {
        m_backdrop.reset(); // its art goes before the next backdrop takes its own
        m_id = std::move(asked);
        m_backdrop = openAsked(device);
    }
}

TitleBackdrop& TitleBackdropSlot::backdrop(TitleBackdrop& darkLegacy) {
    return m_backdrop != nullptr ? *m_backdrop : darkLegacy;
}

std::string_view TitleBackdropSlot::shown() const {
    return m_backdrop != nullptr ? m_backdrop->id() : kDarkLegacyTitleBackdrop;
}

void TitleBackdropSlot::close() {
    m_backdrop.reset();
    m_retired.reset();
    m_backdrops = nullptr;
    m_id.clear();
}

std::unique_ptr<TitleBackdrop> TitleBackdropSlot::openAsked(RenderDevice& device) {
    if (m_backdrops == nullptr || m_id == kDarkLegacyTitleBackdrop) {
        return nullptr;
    }
    // An id no expansion offers, such as one a later build knows, is Dark Legacy's without a
    // word; a backdrop offered is asked for even when it cannot be drawn, so that its opener
    // says why.
    const std::span<const TitleBackdropOffer> offers = m_backdrops->offers();
    if (std::ranges::none_of(
            offers, [this](const TitleBackdropOffer& offer) { return offer.id == m_id; })) {
        return nullptr;
    }
    try {
        return m_backdrops->open(m_id, device);
    } catch (const std::exception& error) {
        log::warn("Title screen: the {} background did not open ({}); drawing Dark Legacy's", m_id,
                  error.what());
        return nullptr;
    }
}

void TitleBackdropSlot::retire(const std::exception& error) {
    log::warn("Title screen: the {} background failed ({}); drawing Dark Legacy's for the rest of "
              "the title",
              m_id, error.what());
    m_retired = std::move(m_backdrop);
}

} // namespace gdl::game
