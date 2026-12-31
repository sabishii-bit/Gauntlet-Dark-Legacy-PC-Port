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
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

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

struct AddonPageScrollState {
    s32 heldDirection = 0;
    s32 heldTicks = 0;
    usize repeatRung = 0;
    f32 partOfANotch = 0.0f;
    bool isDraggingTheBar = false;
};

class AddonPageFacade {
public:
    bool open(RenderDevice& device, AddonPageLinks links);
    void close(RenderDevice& device);
    bool isOpen() const noexcept { return m_page.has_value(); }
    MenuEvent update(RenderDevice& device, const MenuInput& rawInput, s32 ticks);
    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height);

private:
    struct OpenPage {
        explicit OpenPage(AddonPageLinks links)
            : addons(std::move(links.addons)), words(std::move(links.words)),
              pictures(std::move(links.rasterizer)) {}

        AddonPageContentProxy addons;
        AddonPageLinks::Words words;
        SystemTextFlyweight pictures;
        AddonPageWindowIterator window;
        AddonPageScrollState scroll;
        Mat4 pointerTransform{1.0f};
        std::vector<AddonPageText> aboveTheBar;
        std::vector<AddonPageText> belowTheBar;
    };

    static bool followList(OpenPage& page);
    static void arrange(OpenPage& page, RenderDevice& device);
    std::optional<std::string> letGo(RenderDevice& device);

    std::optional<OpenPage> m_page;
};

} // namespace gdl::game
