#include "game/app/PositionCommand.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <utility>

#include "engine/addons/package/PackageLimits.h"

#include "game/console/ConsoleUsage.h"
#include "game/console/DevConsole.h"
#include "game/players/PlayerActor.h"
#include "game/scenes/PlayScene.h"

namespace gdl::game {

namespace {

constexpr std::string_view kSummary = "prints where you stand, for a stage list's point";
constexpr s64 kScale = PackageLimits::kDecimalScale;

static_assert(kScale == 10'000);

std::string coordinateText(f32 coordinate) {
    const s64 number = std::llround(static_cast<f64>(coordinate) * static_cast<f64>(kScale));
    const s64 distance = std::abs(number);
    std::string text = std::format("{}{}", number < 0 ? "-" : "", distance / kScale);
    if (const s64 fraction = distance % kScale; fraction != 0) {
        text += std::format(".{:04}", fraction);
        text.erase(text.find_last_not_of('0') + 1);
    }
    return text;
}

} // namespace

PositionCommand::PositionCommand(PositionAccess access) : m_access(std::move(access)) {}

std::string PositionCommand::textOf(const Vec3& position) {
    return std::format("{}, {}, {}", coordinateText(position.x), coordinateText(position.y),
                       coordinateText(position.z));
}

std::string PositionCommand::summary() const {
    return std::string(kSummary);
}

void PositionCommand::run(DevConsole& console, Arguments arguments) {
    if (!arguments.empty()) {
        console.print(consoleUsage(std::array{std::pair{name(), kSummary}}));
        return;
    }
    console.print(answer());
}

std::string PositionCommand::answer() const {
    const PlayScene* scene = m_access.scene();
    if (scene == nullptr) {
        return "Nothing is in play.";
    }
    const PlayerActor* actor = scene->actor(m_access.player());
    return actor != nullptr ? textOf(actor->position()) : "Nobody is in.";
}

} // namespace gdl::game
