#pragma once

#include <string>

namespace gdl::game {

/** A look for the after-level results and shop that an optional expansion offers. */
struct ShopStyleOffer {
    std::string id;      ///< as the settings name it; never kDarkLegacyShopStyle
    std::string label;   ///< the text id of its name
    bool usable = false; ///< whether this installation holds every file the look needs

    bool operator==(const ShopStyleOffer&) const = default;
};

} // namespace gdl::game
