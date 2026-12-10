#include "expansions/shared/scenes/LegendsLoadingScreen.h"

#include "engine/io/AssetLocator.h"
#include "engine/platform/Paths.h"

#include "expansions/shared/scenes/LegendsLevel.h"

namespace gdl::game {

namespace {

/** The native files' folder of the extraction a Dreamcast level folder belongs to. */
std::filesystem::path nativeRootOf(const std::filesystem::path& level) {
    return level.parent_path().parent_path();
}

} // namespace

bool LegendsLoadingScreen::shownBefore(LegendsPlatform platform,
                                       const std::filesystem::path& directory) {
    if (platform != LegendsPlatform::Dreamcast || !directory.has_filename()) {
        return false;
    }
    const AssetLocator maps{nativeRootOf(directory) / "maps" / directory.filename()};
    return maps.find("objects.rom").has_value() && maps.find("textures.rom").has_value();
}

bool LegendsLoadingScreen::open(RenderDevice& device, LegendsPlatform platform,
                                const std::filesystem::path& directory, SoundPlayer* output) {
    close();
    return shownBefore(platform, directory) &&
           m_dreamcast.open(device, nativeRootOf(directory), paths::utf8(directory.filename()),
                            output);
}

bool LegendsLoadingScreen::update(f32 seconds, const ImportedLevel* departing) {
    const auto* const level = dynamic_cast<const LegendsLevel*>(departing);
    return m_dreamcast.update(seconds, level != nullptr && level->announcerBusy());
}

} // namespace gdl::game
