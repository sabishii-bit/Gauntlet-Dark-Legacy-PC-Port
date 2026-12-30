#include "game/addons/play/ScriptedLaneProxy.h"

#include "engine/addons/lane/LaneTail.h"
#include "engine/addons/lane/LaneTailBuilder.h"

namespace gdl::test {

ScriptedLaneProxy& ScriptedLaneProxy::answer(game::PlacementWord word, usize times) {
    m_script.insert(m_script.end(), times, word);
    return *this;
}

ScriptedLaneProxy& ScriptedLaneProxy::answerFromNowOn(game::PlacementWord word) {
    m_usualWord = word;
    return *this;
}

game::PlacementReport ScriptedLaneProxy::place(std::string_view line, u64 tick) {
    const std::vector<u8> bytes(line.begin(), line.end());
    const LaneTailReading reading = LaneTailBuilder::read(bytes);
    const game::PlacementOrigin origin{
        .addon = reading.tail.addon, .source = reading.tail.source, .serial = reading.tail.serial};
    m_carried.push_back(CarriedLine{.text = std::string(line), .tick = tick, .origin = origin});
    if (reading.fault != LaneTailFault::None) {
        return game::PlacementReport{
            .word = game::PlacementWord::Form, .count = 0, .origin = origin};
    }
    const game::PlacementWord word = nextWord();
    const u8 count = word == game::PlacementWord::Placed ? 1 : 0;
    return game::PlacementReport{.word = word, .count = count, .origin = origin};
}

game::PlacementWord ScriptedLaneProxy::nextWord() {
    if (m_script.empty()) {
        return m_usualWord;
    }
    const game::PlacementWord word = m_script.front();
    m_script.pop_front();
    return word;
}

} // namespace gdl::test
