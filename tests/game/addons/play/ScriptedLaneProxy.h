#pragma once

#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementReport.h"

namespace gdl::test {

struct CarriedLine {
    std::string text;
    u64 tick = 0;
    game::PlacementOrigin origin{};
};

class ScriptedLaneProxy {
public:
    ScriptedLaneProxy& answer(game::PlacementWord word, usize times = 1);
    ScriptedLaneProxy& answerFromNowOn(game::PlacementWord word);

    game::PlacementReport place(std::string_view line, u64 tick);

    const std::vector<CarriedLine>& carried() const noexcept { return m_carried; }

private:
    game::PlacementWord nextWord();

    std::deque<game::PlacementWord> m_script;
    game::PlacementWord m_usualWord = game::PlacementWord::Placed;
    std::vector<CarriedLine> m_carried;
};

} // namespace gdl::test
