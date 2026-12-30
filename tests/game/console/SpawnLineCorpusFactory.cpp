#include "game/console/SpawnLineCorpusFactory.h"

#include <algorithm>
#include <array>
#include <format>
#include <span>

#include "engine/core/Types.h"

#include "game/console/SpawnRequest.h"
#include "game/critters/CombatantKind.h"
#include "game/enemies/EnemyKinds.h"
#include "game/rollback/SharedConsoleWords.h"

namespace gdl::test {

namespace {

using game::SpawnRequest;
using Words = std::vector<std::string>;

constexpr std::array<s32, 3> kKindsInFull{game::kGruntKind, game::kDeathKind, game::kItKind};
constexpr std::string_view kAbsent = "-";

struct Endings {
    Words tiers;
    Words counts;
    Words maps;
};

Words product(const Words& heads, const Words& tails) {
    Words joined;
    joined.reserve(heads.size() * tails.size());
    for (const std::string& head : heads) {
        for (const std::string& tail : tails) {
            joined.push_back(tail.empty() ? head : std::format("{} {}", head, tail));
        }
    }
    return joined;
}

Words sequence(Words first, const Words& second) {
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

Words categories() {
    return {"",     "enemy", "Enemy",  "critter", "Critter", "generator", "Generator",
            "item", "Item",  "pickup", "Pickup",  "object",  "Object"};
}

Words kindsInFull() {
    Words kinds;
    for (const s32 kind : kKindsInFull) {
        kinds.emplace_back(game::enemyKind(kind).name);
    }
    return kinds;
}

Words kindsInBrief() {
    Words kinds;
    for (s32 kind = 0; kind < game::kEnemyKindCount; ++kind) {
        if (game::spawnableEnemy(kind) && !std::ranges::contains(kKindsInFull, kind)) {
            kinds.emplace_back(game::enemyKind(kind).name);
        }
    }
    return kinds;
}

Words namesInFull() {
    const Words gargoyles = product({"gargoyle"}, {"", "eagl", "lion", "serp", "bat"});
    return sequence(sequence(kindsInFull(), {"special", "golem", "general"}),
                    sequence(gargoyles, {"LANTERN", "Old_Bell", "paper_kite", "mill_wheel#3",
                                         "WOODEN_HOOP", "q7"}));
}

Words linesOf(const Words& names, const Endings& endings) {
    const Words heads = product(product({"spawn"}, categories()), names);
    const Words numbers = sequence({""}, product(endings.tiers, endings.counts));
    return product(product(product(heads, numbers), endings.maps), {"", "spare"});
}

std::string kindName(SpawnRequest::Kind kind) {
    switch (kind) {
    case SpawnRequest::Kind::Enemy: return "enemy";
    case SpawnRequest::Kind::Critter: return "critter";
    case SpawnRequest::Kind::Generator: return "generator";
    case SpawnRequest::Kind::Item: return "item";
    case SpawnRequest::Kind::Object: return "object";
    case SpawnRequest::Kind::Thing: return "thing";
    }
    return "unknown";
}

std::string_view orAbsent(std::string_view value) {
    return value.empty() ? kAbsent : value;
}

std::string accepted(const SpawnRequest& request) {
    const std::string_view enemy =
        request.enemyKind < 0 ? kAbsent : game::enemyKind(request.enemyKind).name;
    const std::string_view critter = request.critter == game::CombatantKind::Unknown
                                         ? kAbsent
                                         : game::combatantKindName(request.critter);
    return std::format("{}|{}|{}|{}|{}|{}|{}|{}|{}", kindName(request.kind), enemy, critter,
                       orAbsent(request.form), request.brood ? "brood" : kAbsent, request.tier,
                       request.count, orAbsent(request.map.value_or("")), orAbsent(request.name));
}

std::string refused(std::string_view reason) {
    std::string answer = "!";
    for (const char letter : reason) {
        if (letter == '\n') {
            answer += "\\n";
        } else {
            answer += letter;
        }
    }
    return answer;
}

} // namespace

std::vector<std::string> SpawnLineCorpusFactory::lines() {
    return sequence(linesOf(namesInFull(), {.tiers = {"-1", "0", "1", "2", "3", "4", "99", "x"},
                                            .counts = {"", "0", "1", "20", "21"},
                                            .maps = {"", "e1", "Z99"}}),
                    linesOf(sequence(kindsInBrief(), {"nobody"}),
                            {.tiers = {"2"}, .counts = {"", "20"}, .maps = {"", "e1"}}));
}

std::string SpawnLineCorpusFactory::answerTo(std::string_view line) {
    const Words words = game::splitConsoleWords(line);
    const usize command = std::min<usize>(words.size(), 1);
    const auto request = game::parseSpawn(std::span(words).subspan(command));
    return request.has_value() ? accepted(*request) : refused(request.error());
}

} // namespace gdl::test
