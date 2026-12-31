#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/SystemFont.h"
#include "engine/ui/SystemTextFlyweight.h"

#include "game/menu/addons/AddonPageContentProxy.h"
#include "game/menu/addons/AddonPageWindowIterator.h"

namespace gdl::game {

struct AddonPageLinks {
    using Words = std::function<std::string(std::string_view id)>;

    AddonPageContentProxy::Source addons;
    Words words;
    SystemTextFlyweight::Rasterizer rasterizer = rasterizeSystemText;
};

struct AddonPageText {
    std::string text;
    Rect area;
    Color color;
};

class AddonPageFacade {
public:
    bool open(RenderDevice& device, AddonPageLinks links);
    void close(RenderDevice& device);
    bool isOpen() const noexcept { return m_page.has_value(); }
    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height) const;

private:
    struct OpenPage {
        explicit OpenPage(AddonPageLinks links)
            : addons(std::move(links.addons)), words(std::move(links.words)),
              pictures(std::move(links.rasterizer)) {}

        AddonPageContentProxy addons;
        AddonPageLinks::Words words;
        SystemTextFlyweight pictures;
        AddonPageWindowIterator window;
        std::vector<AddonPageText> aboveTheBar;
        std::vector<AddonPageText> belowTheBar;
    };

    static void arrange(OpenPage& page, RenderDevice& device);
    std::optional<std::string> letGo(RenderDevice& device);

    std::optional<OpenPage> m_page;
};

} // namespace gdl::game
