#pragma once

#include <functional>
#include <memory>
#include <optional>

#include "engine/addons/store/MountedAddonList.h"

#include "game/menu/addons/AddonPageContent.h"

namespace gdl::game {

class AddonPageContentProxy {
public:
    using Source = std::function<std::shared_ptr<const MountedAddonList>()>;

    explicit AddonPageContentProxy(Source source);

    const AddonPageContent& content() const noexcept { return m_content; }
    bool refresh();

private:
    Source m_source;
    AddonPageContent m_content;
    std::optional<std::weak_ptr<const MountedAddonList>> m_lastRead;
};

} // namespace gdl::game
