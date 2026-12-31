#include "game/menu/addons/AddonPageContentProxy.h"

#include <memory>
#include <utility>

#include "engine/addons/store/MountedAddonList.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageRowBuilder.h"

namespace gdl::game {

namespace {

bool haveOneOwner(const std::weak_ptr<const MountedAddonList>& read,
                  const std::shared_ptr<const MountedAddonList>& given) noexcept {
    return !read.owner_before(given) && !given.owner_before(read);
}

} // namespace

AddonPageContentProxy::AddonPageContentProxy(Source source) : m_source(std::move(source)) {}

bool AddonPageContentProxy::refresh() {
    const std::shared_ptr<const MountedAddonList> list = m_source ? m_source() : nullptr;
    if (m_lastRead.has_value() && haveOneOwner(*m_lastRead, list)) {
        return false;
    }
    AddonPageContent next = AddonPageRowBuilder::contentOf(list.get());
    const bool changed = !m_lastRead.has_value() || next != m_content;
    m_content = std::move(next);
    m_lastRead.emplace(list);
    return changed;
}

} // namespace gdl::game
