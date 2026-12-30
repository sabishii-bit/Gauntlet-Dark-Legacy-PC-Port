#pragma once

#include <optional>
#include <variant>

#include "game/addons/AddonVerbCommand.h"

namespace gdl::test {

class AcceptedAddonAdapter {
public:
    static std::optional<game::AcceptedAddon>
    fromOutcome(const std::optional<game::AddonVerbOutcome>& outcome) {
        const auto* accepted = outcome ? std::get_if<game::AcceptedAddon>(&*outcome) : nullptr;
        return accepted != nullptr ? std::optional{*accepted} : std::nullopt;
    }
};

} // namespace gdl::test
