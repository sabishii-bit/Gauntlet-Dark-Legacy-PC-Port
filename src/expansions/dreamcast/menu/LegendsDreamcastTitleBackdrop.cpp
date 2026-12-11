#include "expansions/dreamcast/menu/LegendsDreamcastTitleBackdrop.h"

#include <algorithm>
#include <array>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/render/Image.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"

#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/hud/LegendsHudArt.h"

namespace gdl::game {

namespace {

constexpr u32 kPictureWidth = 512;
constexpr u32 kPictureHeight = 384;

/** A tile of the picture, where it stands and the size it must have. FUN_8c09c960 creates the
 * eight at (x, y) of the bottom-up screen (8c09c9ca..8c09ca3e), their tops 384 - y down. */
struct TilePlace {
    std::string_view name;
    u32 x;
    u32 y;
    u32 width;
    u32 height;
};
constexpr std::array<TilePlace, 8> kTiles{{{"OPTION_BACK_00", 0, 0, 256, 32},
                                           {"OPTION_BACK_01", 256, 0, 256, 32},
                                           {"OPTION_BACK_02", 0, 32, 256, 256},
                                           {"OPTION_BACK_03", 256, 32, 256, 256},
                                           {"OPTION_BACK_04", 0, 288, 256, 64},
                                           {"OPTION_BACK_05", 256, 288, 256, 64},
                                           {"OPTION_BACK_06", 0, 352, 256, 32},
                                           {"OPTION_BACK_07", 256, 352, 256, 32}}};

/** Picture `name` of `pictures`, decoded; null for none or one borrowed from another set. */
const formats::LegendsMapTexture* pictureIn(std::span<const formats::LegendsMapTexture> pictures,
                                            std::string_view name) {
    const auto found = std::ranges::find(pictures, name, &formats::LegendsMapTexture::name);
    return found == pictures.end() || found->external || found->image.pixels.empty() ? nullptr
                                                                                     : &*found;
}

/** Picture `name` of `pictures`, decoded; throws, naming it, when there is none. */
const formats::LegendsMapTexture&
requiredPicture(std::span<const formats::LegendsMapTexture> pictures, std::string_view name) {
    const formats::LegendsMapTexture* picture = pictureIn(pictures, name);
    if (picture == nullptr) {
        throw FormatError(
            std::format("{} holds no {}", LegendsDreamcastTitleBackdrop::kStaticObjects, name));
    }
    return *picture;
}

} // namespace

Image LegendsDreamcastTitleBackdrop::joinPicture(
    std::span<const formats::LegendsMapTexture> pictures) {
    Image picture = Image::filled(kPictureWidth, kPictureHeight, Color::black());
    for (const TilePlace& place : kTiles) {
        const formats::LegendsMapTexture& tile = requiredPicture(pictures, place.name);
        if (tile.image.width != place.width || tile.image.height != place.height ||
            tile.image.pixels.size() != usize{place.width} * place.height * 4) {
            throw FormatError(std::format("{}'s {} is {}x{}, not {}x{}", kStaticObjects, place.name,
                                          tile.image.width, tile.image.height, place.width,
                                          place.height));
        }
        for (u32 y = 0; y < place.height; ++y) {
            std::ranges::copy(tile.image.row(y),
                              picture.row(place.y + y).subspan(usize{place.x} * 4).begin());
        }
    }
    return picture;
}

bool LegendsDreamcastTitleBackdrop::load(RenderDevice& device, const std::filesystem::path& root) {
    m_picture.reset();
    m_logo = {};
    const AssetLocator files{root};
    const auto objects = files.find(kStaticObjects);
    const auto textures = files.find(kStaticTextures);
    if (!objects || !textures) {
        return false;
    }
    std::vector<formats::LegendsMapTexture> pictures;
    try {
        pictures = formats::decodeLegendsDreamcastTextures(readFile(*objects), readFile(*textures));
    } catch (const std::exception& error) {
        throw FormatError(
            std::format("{} with {}: {}", kStaticObjects, kStaticTextures, error.what()));
    }
    // Every picture is found before any is uploaded, so a set lacking one leaves nothing behind.
    const Image picture = joinPicture(pictures);
    std::array<const formats::LegendsMapTexture*, 2> logo{};
    for (usize half = 0; half < logo.size(); ++half) {
        logo.at(half) = &requiredPicture(pictures, kLogoPictures.at(half));
    }
    auto uploaded = uploadHudTexture(device, picture.width, picture.height, picture.pixels);
    std::array<std::unique_ptr<Texture>, 2> halves;
    for (usize half = 0; half < logo.size(); ++half) {
        const Image& image = logo.at(half)->image;
        halves.at(half) = uploadHudTexture(device, image.width, image.height, image.pixels);
    }
    m_picture = std::move(uploaded);
    m_logo = std::move(halves);
    return true;
}

void LegendsDreamcastTitleBackdrop::draw(TitleBackdropFrame& frame, const TitleBackdropView& view) {
    if (m_picture == nullptr) {
        return;
    }
    frame.canvas.draw(*m_picture, kScreen);
    if (view.optionsOpen) {
        return;
    }
    for (usize half = 0; half < m_logo.size(); ++half) {
        frame.canvas.draw(*m_logo.at(half), kLogoAreas.at(half));
    }
}

} // namespace gdl::game
