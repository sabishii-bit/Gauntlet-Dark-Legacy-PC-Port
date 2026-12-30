#include "game/addons/play/ActingStageRuleChain.h"

#include <format>

#include "engine/addons/package/ReferenceRuleChain.h"

namespace gdl::game {

namespace {

std::string keyFrom(std::string_view source, std::string_view level) {
    return std::format("{}:{}", source, level);
}

} // namespace

std::optional<std::string> ActingStageRuleChain::keyOf(const OpenedStage& stage) {
    if (stage.isTower || stage.isImportedWorld || stage.realm < 0) {
        return std::nullopt;
    }
    return keyFrom(kBaseSource, stage.level);
}

bool ActingStageRuleChain::actsIn(const ListedStage& listed, std::string_view key) {
    return keyFrom(listed.source, listed.level) == key;
}

} // namespace gdl::game
