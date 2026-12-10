#include "expansions/dreamcast/scenes/LegendsDreamcastMapScreen.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <exception>
#include <format>
#include <utility>

#include "engine/core/Log.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"

#include "expansions/dreamcast/formats/LegendsDreamcastScene.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/shared/hud/LegendsHudArt.h"

namespace gdl::game {

namespace {

constexpr std::string_view kLevelPrefix = "level";
constexpr std::string_view kLoadingTexture = "MAP_LOADING";
constexpr u32 kPictureWidth = 512;
constexpr u32 kPictureHeight = 384;

/** Where a tile stands in the picture and how large it must be. Table 8c148360 gives the
 * corners (0, 383), (256, 383), (0, 127) and (256, 127) of the bottom-up screen. */
struct TilePlace {
    u32 x;
    u32 y;
    u32 width;
    u32 height;
};
constexpr std::array<TilePlace, 4> kTiles{
    {{0, 0, 256, 256}, {256, 0, 256, 256}, {0, 256, 256, 128}, {256, 256, 256, 128}}};

/** A level folder's code as its pictures and sounds spell it: "levela1" gives "A1". */
std::string levelCode(std::string_view level) {
    if (level.size() <= kLevelPrefix.size() || !level.starts_with(kLevelPrefix)) {
        return {};
    }
    std::string code{level.substr(kLevelPrefix.size())};
    std::ranges::transform(code, code.begin(), [](unsigned char letter) {
        return static_cast<char>(std::toupper(letter));
    });
    return code;
}

const formats::LegendsMapTexture* find(std::span<const formats::LegendsMapTexture> set,
                                       std::string_view name) {
    const auto found = std::ranges::find(set, name, &formats::LegendsMapTexture::name);
    return found == set.end() ? nullptr : &*found;
}

} // namespace

u8 LegendsDreamcastMapScreen::loadingAlpha(u32 frame) {
    s32 transparency = static_cast<s32>(frame & 15U) * 34;
    if (transparency > 255) {
        transparency = 255 - transparency;
    }
    return static_cast<u8>(255 - std::max(transparency, 0));
}

std::optional<char> LegendsDreamcastMapScreen::jingleRealm(std::string_view level) {
    const std::string code = levelCode(level);
    // Banks MAP_A to MAP_H; FUN_8c0dce00 passes over world 13, the Tower, and the letter S.
    if (code.empty() || code.front() < 'A' || code.front() > 'H') {
        return std::nullopt;
    }
    return code.front();
}

Image LegendsDreamcastMapScreen::joinTiles(std::span<const formats::LegendsMapTexture> set,
                                           std::string_view level) {
    const std::string code = levelCode(level);
    if (code.empty()) {
        return {};
    }
    Image picture = Image::filled(kPictureWidth, kPictureHeight, Color::black());
    for (usize i = 0; i < kTiles.size(); ++i) {
        const TilePlace& place = kTiles[i];
        const auto* tile = find(set, std::format("MAP_{}_{:02}", code, i));
        if (tile == nullptr || tile->image.width != place.width ||
            tile->image.height != place.height ||
            tile->image.pixels.size() != usize{place.width} * place.height * 4) {
            return {};
        }
        for (u32 y = 0; y < place.height; ++y) {
            const auto from = std::span(tile->image.pixels)
                                  .subspan(usize{y} * place.width * 4, usize{place.width} * 4);
            std::ranges::copy(from, picture.row(place.y + y).subspan(usize{place.x} * 4).begin());
        }
    }
    return picture;
}

bool LegendsDreamcastMapScreen::open(RenderDevice& device, const std::filesystem::path& nativeRoot,
                                     std::string_view level, SoundPlayer* output) {
    close();
    try {
        const AssetLocator files{nativeRoot / "maps" / level};
        const auto objects = files.find("objects.rom");
        const auto pixels = files.find("textures.rom");
        if (!objects || !pixels) {
            return false; // a secret level: the original shows no picture either
        }
        const auto set =
            formats::decodeLegendsDreamcastTextures(readFile(*objects), readFile(*pixels));
        const Image picture = joinTiles(set, level);
        if (picture.pixels.empty()) {
            log::warn("Dreamcast map screen: {} has no whole map picture", level);
            return false;
        }
        m_picture = uploadHudTexture(device, picture.width, picture.height, picture.pixels);
        if (const auto* label = find(set, kLoadingTexture);
            label != nullptr && !label->image.pixels.empty()) {
            m_loading = uploadHudTexture(device, label->image.width, label->image.height,
                                         label->image.pixels);
        }
    } catch (const std::exception& error) {
        log::warn("Dreamcast map screen: {}: {}", level, error.what());
        close();
        return false;
    }
    if (output == nullptr) {
        return true;
    }
    // The sounds are an optional part of the extraction: the picture stands without them.
    try {
        if (!m_sounds.open(nativeRoot) || !m_speech.open(nativeRoot)) {
            return true;
        }
        m_output = output;
        if (const auto realm = jingleRealm(level)) {
            m_jingle = m_sounds.namedToken(std::format("S_MAP_{}", *realm));
            if (m_jingle) {
                m_jingleSound = m_sounds.play(*output, *m_jingle, kJingleVolume);
            }
        }
        const std::string dataName = formats::dreamcastLegendsWorldDataFile(level);
        const auto data = dataName.empty() ? std::nullopt : AssetLocator{nativeRoot}.find(dataName);
        if (data) {
            if (const auto scope = formats::dreamcastLegendsFixtureScope(readFile(*data), level)) {
                m_speech.setEntry(*scope);
                m_phraseSeconds = m_speech.seconds(m_speech.entryCue());
            }
        }
    } catch (const std::exception& error) {
        log::warn("Dreamcast map screen: {} is shown without its sounds: {}", level, error.what());
    }
    return true;
}

void LegendsDreamcastMapScreen::close() {
    if (m_output != nullptr) {
        m_output->stop(m_jingleSound);
        m_speech.stop(*m_output);
    }
    m_output = nullptr;
    m_jingle.reset();
    m_jingleSound = kNoSound;
    m_picture.reset();
    m_loading.reset();
    m_frameClock = 0;
    m_frame = 0;
    m_waited = 0;
    m_phraseSeconds = 0;
    m_spoken = 0;
    m_announced = false;
    m_spoke = false;
}

bool LegendsDreamcastMapScreen::update(f32 seconds, bool announcerBusy) {
    if (!isOpen()) {
        return false;
    }
    m_frameClock += std::max(seconds, 0.0f) * kFramesPerSecond;
    while (m_frameClock >= 1.0f) {
        m_frameClock -= 1.0f;
        ++m_frame;
    }
    bool speaking = false;
    if (m_output != nullptr) {
        if (!m_announced) {
            m_waited += seconds;
            if (!announcerBusy || m_waited >= kAnnouncerWaitSeconds) {
                m_announced = true;
                m_spoke = m_speech.enqueue(*m_output, m_speech.entryCue());
            }
        } else {
            m_spoken += seconds;
        }
        // The phrase is timed by its own clips, so a mixer that never plays cannot hold the
        // screen; one still sounding past them is given a moment to end.
        speaking = !m_announced || (m_spoke && (m_spoken < m_phraseSeconds ||
                                                (m_speech.playing(*m_output) &&
                                                 m_spoken < m_phraseSeconds + kPhraseTailSeconds)));
    }
    return m_frame < kLeastFrames || speaking;
}

void LegendsDreamcastMapScreen::draw(Canvas& canvas) const {
    if (!isOpen()) {
        return;
    }
    canvas.fillScreen(Color::black()); // beside the picture on a screen wider than it
    canvas.draw(*m_picture, Rect{0.0f, 0.0f, kWidth, kHeight});
    if (m_loading != nullptr) {
        canvas.draw(*m_loading, kLoadingArea, Color::rgba(255, 255, 255, loadingAlpha(m_frame)));
    }
}

} // namespace gdl::game
