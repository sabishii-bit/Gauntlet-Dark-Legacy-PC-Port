#pragma once

#include <memory>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/core/Types.h"

namespace gdl::game {

struct RunnableAddon {
    EscapedText folderPath = EscapedText::ofNoFile();
    std::vector<u8> image;
    std::unique_ptr<const AcceptedPackage> package;
    std::vector<s32> settingValues;
};

} // namespace gdl::game
