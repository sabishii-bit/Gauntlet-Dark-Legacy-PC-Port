#include "expansions/n64/menu/LegendsN64TitleBackdrop.h"

#include <array>
#include <exception>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Log.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/ui/Canvas.h"

#include "expansions/n64/formats/LegendsN64Movie.h"

namespace gdl::game {

bool LegendsN64TitleBackdrop::load(RenderDevice& device, const std::filesystem::path& root) {
    const AssetLocator files{root};
    std::array<std::filesystem::path, kRequiredFiles.size()> found;
    for (usize i = 0; i < kRequiredFiles.size(); ++i) {
        const auto file = files.find(kRequiredFiles[i]);
        if (!file) {
            return false;
        }
        found[i] = *file;
    }
    formats::LegendsN64Movie movie;
    try {
        movie = formats::decodeLegendsN64Movie(readFile(found[2]));
    } catch (const std::exception& error) {
        throw FormatError(std::format("{}: {}", kMovie, error.what()));
    }
    const std::vector<u8> program = readFile(found[3]);
    std::vector<std::string> warnings;
    if (!m_scene.load(device, found[0].parent_path(), movie, program, warnings)) {
        return false;
    }
    for (const std::string& warning : warnings) {
        log::warn("Title screen: the N64 background's movie: {}", warning);
    }
    return true;
}

Mat4 LegendsN64TitleBackdrop::toCanvas(const Mat4& screen) {
    // The 4:3 frustum fills the whole 416x220 frame (assumed: the movie code sets no other
    // viewport, and the floor overfills it evenly), which the video interface shows as
    // LegendsN64Frame places it. Depth passes through.
    const Mat4 onFrame =
        glm::scale(glm::translate(Mat4{1.0f}, Vec3{kFrame.x + kFrame.width / 2.0f,
                                                   kFrame.y + kFrame.height / 2.0f, 0.0f}),
                   Vec3{kFrame.width / 2.0f, -kFrame.height / 2.0f, 1.0f});
    return screen * onFrame;
}

bool LegendsN64TitleBackdrop::drawScene(const TitleBackdropScene& scene,
                                        const TitleBackdropView& view) {
    m_scene.draw(scene.device, toCanvas(scene.screen),
                 LegendsN64MovieScene::frameAt(view.time, view.tickRate));
    return true;
}

void LegendsN64TitleBackdrop::draw(TitleBackdropFrame& frame, const TitleBackdropView& /*view*/) {
    frame.canvas.maskOutside(kPicture);
}

} // namespace gdl::game
