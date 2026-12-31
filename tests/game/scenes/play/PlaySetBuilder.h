#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace gdl::test {

class PlaySetBuilder {
public:
    static constexpr u8 kWalker = 0;
    static constexpr u8 kFloor = 1;
    static constexpr u8 kStranger = 2;
    static constexpr u8 kArtless = 3;
    static constexpr u8 kTreasure = 4;

    static PackageId idOf(u8 number);
    static game::StageListEntry arrival(std::string_view id, u8 thing = kWalker);

    PlaySetBuilder& addon(u8 number, std::vector<game::StageListEntry> arrivals,
                          std::string_view level = SyntheticStageBuilder::kStage);
    std::shared_ptr<const game::AddonPlaySet> build() const;

private:
    static std::shared_ptr<const AcceptedPackage> package();

    game::AddonPlaySet m_set;
};

} // namespace gdl::test
