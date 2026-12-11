#pragma once

#include <array>
#include <filesystem>
#include <string_view>

#include "engine/assets/TextureSet.h"
#include "engine/core/Types.h"

#include "game/menu/TitleBackdrop.h"

namespace gdl::game {

/** Dark Legacy's own title backdrop: TITLE's four tiles, the logo baked into them, and the glow
 * that turns over the logo, fading as the title's view says (attract.c 235-407). The title
 * always holds it, so that a backdrop another game offers falls back to it at once. */
class DarkLegacyTitleBackdrop final : public TitleBackdrop {
public:
    static constexpr s32 kGlowFrames = 10;

    /** Takes TITLE's tiles and glow from under `unpackedRoot` and uploads them; false, with a
     * warning, when one is missing. */
    bool load(RenderDevice& device, const std::filesystem::path& unpackedRoot);
    /** Lets its textures go; the device must be done with them. */
    void release();

    std::string_view id() const override;
    void draw(TitleBackdropFrame& frame, const TitleBackdropView& view) override;

private:
    TextureSet m_textures;
    std::array<u32, 4> m_tiles{};
    u32 m_glowBase = 0;
};

} // namespace gdl::game
