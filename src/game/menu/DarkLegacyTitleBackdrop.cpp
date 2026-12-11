#include "game/menu/DarkLegacyTitleBackdrop.h"

#include <array>
#include <filesystem>
#include <format>
#include <string_view>
#include <utility>

#include "engine/assets/TextureSet.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/platform/Paths.h"
#include "engine/ui/Canvas.h"

#include "game/config/GameConfig.h"

namespace gdl::game {

namespace {

constexpr std::string_view kTitleDirectory = "TITLE";
constexpr std::string_view kGlowTexture = "GLOWCROP_";
constexpr s32 kGlowX = 192;
constexpr s32 kGlowSize = 128;
constexpr s32 kGlowFrameShift = 2; ///< the glow turns a frame every four ticks

constexpr std::array<std::pair<s32, s32>, 4> kTilePositions{
    {{0, 0}, {256, 0}, {0, 256}, {256, 256}}};

} // namespace

bool DarkLegacyTitleBackdrop::load(RenderDevice& device,
                                   const std::filesystem::path& unpackedRoot) {
    if (!m_textures.load(unpackedRoot / kTitleDirectory)) {
        log::warn("Title screen: unpacked textures not found under {} (run gdlunpack)",
                  paths::utf8(unpackedRoot));
        return false;
    }
    for (usize i = 0; i < m_tiles.size(); ++i) {
        const auto index = m_textures.find(std::format("TITLE{:02}", i));
        if (!index.has_value()) {
            log::warn("Title screen: texture TITLE{:02} is missing", i);
            return false;
        }
        m_tiles[i] = *index;
        m_textures.texture(device, *index);
    }
    const auto glow = m_textures.find(kGlowTexture);
    if (!glow.has_value() || *glow + kGlowFrames > m_textures.size()) {
        log::warn("Title screen: glow animation is missing");
        return false;
    }
    m_glowBase = *glow;
    for (s32 frame = 0; frame < kGlowFrames; ++frame) {
        m_textures.texture(device, m_glowBase + static_cast<u32>(frame));
    }
    return true;
}

void DarkLegacyTitleBackdrop::release() {
    m_textures.releaseTextures();
}

std::string_view DarkLegacyTitleBackdrop::id() const {
    return kDarkLegacyTitleBackdrop;
}

void DarkLegacyTitleBackdrop::draw(TitleBackdropFrame& frame, const TitleBackdropView& view) {
    for (usize i = 0; i < m_tiles.size(); ++i) {
        const TextureSetEntry& entry = m_textures.entry(m_tiles[i]);
        const Rect area{static_cast<f32>(kTilePositions[i].first),
                        static_cast<f32>(kTilePositions[i].second), static_cast<f32>(entry.width),
                        static_cast<f32>(entry.height)};
        frame.canvas.draw(m_textures.texture(frame.device, m_tiles[i]), area);
    }
    if (view.logoHidden || view.logoOpacity == 0) {
        return;
    }
    const auto glowFrame = static_cast<u32>((view.time >> kGlowFrameShift) % kGlowFrames);
    frame.canvas.draw(m_textures.texture(frame.device, m_glowBase + glowFrame),
                      Rect{static_cast<f32>(kGlowX), 0.0f, static_cast<f32>(kGlowSize),
                           static_cast<f32>(kGlowSize)},
                      Color::white().withAlpha(view.logoOpacity));
}

} // namespace gdl::game
