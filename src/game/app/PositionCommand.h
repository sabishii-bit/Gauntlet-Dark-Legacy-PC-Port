#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/console/ConsoleCommand.h"
#include "game/console/ConsoleReach.h"

namespace gdl::game {

class PlayScene;

struct PositionAccess {
    std::function<const PlayScene*()> scene;
    std::function<s32()> player;
};

class PositionCommand final : public ConsoleCommand {
public:
    explicit PositionCommand(PositionAccess access);

    static std::string textOf(const Vec3& position);

    std::string_view name() const override { return "position"; }
    std::string summary() const override;
    ConsoleReach reach() const override { return ConsoleReach::OfflineOnly; }
    void run(DevConsole& console, Arguments arguments) override;

private:
    std::string answer() const;

    PositionAccess m_access;
};

} // namespace gdl::game
