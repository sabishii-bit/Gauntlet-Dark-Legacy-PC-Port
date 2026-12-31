#include "game/scenes/play/PlaySetBuilder.h"

#include <format>
#include <optional>
#include <string>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"

#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/catalog/GameTablesFactory.h"

namespace gdl::test {
namespace {

constexpr std::string_view kSamplePalette =
    R"([{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}])";
constexpr std::string_view kPalette =
    R"([{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"},)"
    R"({"name":"plate","kind":"object","ref":"base:objects#FLOOR","lender":"base:TEST"},)"
    R"({"name":"stranger","kind":"enemy","ref":"base:enemies#NOBODY"},)"
    R"({"name":"artless","kind":"enemy","ref":"base:enemies#DEM"},)"
    R"({"name":"treasure","kind":"item","ref":"base:items#TIN_CUP"}])";

} // namespace

PackageId PlaySetBuilder::idOf(u8 number) {
    PackageId id;
    id.bytes.at(0) = number;
    return id;
}

game::StageListEntry PlaySetBuilder::arrival(std::string_view id, u8 thing) {
    game::StageListEntry entry;
    entry.id = game::StageEntryName(id);
    entry.paletteEntry = thing;
    return entry;
}

PlaySetBuilder& PlaySetBuilder::addon(u8 number, std::vector<game::StageListEntry> arrivals,
                                      std::string_view level) {
    game::PlayableAddon addon;
    addon.id = idOf(number);
    addon.addon = std::format("add-on-{}", number);
    addon.package = package();
    addon.stageLists = {game::StageList{
        .providedEntry = 0,
        .stages = {game::ListedStage{
            .source = "base", .level = std::string(level), .entries = std::move(arrivals)}}}};
    m_set.addons.push_back(std::make_shared<const game::PlayableAddon>(std::move(addon)));
    return *this;
}

std::shared_ptr<const game::AddonPlaySet> PlaySetBuilder::build() const {
    return std::make_shared<const game::AddonPlaySet>(m_set);
}

std::shared_ptr<const AcceptedPackage> PlaySetBuilder::package() {
    static const std::shared_ptr<const AcceptedPackage> kPackage = [] {
        ManifestReading reading = BuiltManifestFacade::read(
            SampleTextFlyweight::changed(SampleTextFlyweight::kWalk, kSamplePalette, kPalette),
            GameTablesFactory::create());
        REQUIRE(reading.refusal == std::nullopt);
        AcceptedPackage package;
        package.manifest = std::move(reading.manifest);
        return std::make_shared<const AcceptedPackage>(std::move(package));
    }();
    return kPackage;
}

} // namespace gdl::test
