#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "game/menu/addons/AddonPageContent.h"
#include "game/menu/addons/AddonPageLimits.h"
#include "game/menu/addons/AddonPageWordFlyweight.h"

using namespace gdl;
using gdl::game::AddonPageKind;
using gdl::game::AddonPageLimits;
using gdl::game::AddonPageWord;
using gdl::game::AddonPageWordFlyweight;
using gdl::game::AddonPageWordRow;

namespace {

using Faults = std::vector<std::string>;
using Texts = std::map<std::string, std::string, std::less<>>;

constexpr std::string_view kPrefix = "addons.";
constexpr std::string_view kPlaceholder = "{}";
constexpr std::string_view kBetweenKinds = ", ";
constexpr std::string_view kMarksOfMarkup = "<>&";
constexpr std::array kStates{AddonRowState::Pending, AddonRowState::Mounted, AddonRowState::LeftOut,
                             AddonRowState::Stopped};

std::string idOf(AddonPageWord word) {
    return std::string(AddonPageWordFlyweight::row(word).id);
}

std::string fault(std::string_view id, std::string_view rule) {
    return std::format("{}: {}", id, rule);
}

std::string_view textOf(const Texts& texts, std::string_view id) {
    const auto found = texts.find(id);
    return found == texts.end() ? std::string_view{} : std::string_view(found->second);
}

bool isPlain(std::string_view text) {
    return std::ranges::all_of(text, [](char letter) {
        return letter >= ' ' && letter <= '~' && !kMarksOfMarkup.contains(letter);
    });
}

bool hasPlaceholders(std::string_view text, usize expected) {
    usize pairs = 0;
    for (usize at = text.find(kPlaceholder); at != std::string_view::npos;
         at = text.find(kPlaceholder, at + kPlaceholder.size())) {
        ++pairs;
    }
    const auto braces =
        std::ranges::count_if(text, [](char letter) { return kPlaceholder.contains(letter); });
    return pairs == expected && static_cast<usize>(braces) == expected * kPlaceholder.size();
}

void judgeWord(const AddonPageWordRow& row, std::string_view text, Faults& faults) {
    if (text.empty()) {
        faults.push_back(fault(row.id, "missing"));
        return;
    }
    if (text.size() > row.longest) {
        faults.push_back(fault(row.id, "too long"));
    }
    if (!isPlain(text)) {
        faults.push_back(fault(row.id, "not plain"));
    }
    if (!hasPlaceholders(text, row.placeholders)) {
        faults.push_back(fault(row.id, "placeholders"));
    }
    if (StoredAddonId::fromText(text).has_value()) {
        faults.push_back(fault(row.id, "could be an id"));
    }
}

void judgeStates(const Texts& texts, Faults& faults) {
    std::set<std::string_view> seen;
    for (const AddonRowState state : kStates) {
        const std::string_view id = AddonPageWordFlyweight::of(state).id;
        const std::string_view text = textOf(texts, id);
        if (!text.empty() && !seen.insert(text).second) {
            faults.push_back(fault(id, "the word of another state"));
        }
    }
}

void judgeKindsLine(const Texts& texts, Faults& faults) {
    const AddonPageWordRow& contents = AddonPageWordFlyweight::row(AddonPageWord::Contents);
    std::string line(textOf(texts, contents.id));
    const usize place = line.find(kPlaceholder);
    if (place == std::string::npos) {
        return;
    }
    line.replace(
        place, kPlaceholder.size(),
        std::format("{}{}{}",
                    textOf(texts, AddonPageWordFlyweight::of(AddonPageKind::StageList).id),
                    kBetweenKinds,
                    textOf(texts, AddonPageWordFlyweight::of(AddonPageKind::RoomPreset).id)));
    if (line.size() > AddonPageLimits::kLongestKindsLine) {
        faults.push_back(fault(contents.id, "too long with both kinds"));
    }
}

void judgeIds(const Texts& texts, Faults& faults) {
    for (const auto& [id, text] : texts) {
        if (!std::ranges::contains(AddonPageWordFlyweight::rows(), std::string_view(id),
                                   &AddonPageWordRow::id)) {
            faults.push_back(fault(id, "not a word of the page"));
        }
    }
}

Faults faultsOf(const Texts& texts) {
    Faults faults;
    for (const AddonPageWordRow& row : AddonPageWordFlyweight::rows()) {
        judgeWord(row, textOf(texts, row.id), faults);
    }
    judgeStates(texts, faults);
    judgeKindsLine(texts, faults);
    judgeIds(texts, faults);
    return faults;
}

Texts textsOfTheGame() {
    const auto table = nlohmann::json::parse(readTextFile(GDL_TEST_TEXT_TABLE));
    Texts texts;
    for (const auto& [id, text] : table.items()) {
        if (id.starts_with(kPrefix)) {
            texts.emplace(id, text.get<std::string>());
        }
    }
    return texts;
}

Texts longestTexts() {
    Texts texts;
    char letter = 'A';
    for (const AddonPageWordRow& row : AddonPageWordFlyweight::rows()) {
        const std::string_view tail = row.placeholders == 0 ? std::string_view{} : kPlaceholder;
        texts.emplace(row.id, std::string(row.longest - tail.size(), letter) + std::string(tail));
        ++letter;
    }
    return texts;
}

Texts longestTextsWith(AddonPageWord word, std::string text) {
    Texts texts = longestTexts();
    texts.insert_or_assign(idOf(word), std::move(text));
    return texts;
}

} // namespace

TEST_CASE("the game's table has a fitting text for each thing that the page says and no other",
          "[game][menu][addon-page]") {
    const Texts texts = textsOfTheGame();
    CHECK(texts.size() == AddonPageWordFlyweight::rows().size());
    const Faults faults = faultsOf(texts);
    CAPTURE(faults);
    CHECK(faults.empty());
}

TEST_CASE("texts of the greatest length fit, and one letter more is found",
          "[game][menu][addon-page]") {
    const Faults faultsAtTheLimit = faultsOf(longestTexts());
    CAPTURE(faultsAtTheLimit);
    REQUIRE(faultsAtTheLimit.empty());
    for (const AddonPageWordRow& row : AddonPageWordFlyweight::rows()) {
        Texts texts = longestTexts();
        texts.find(row.id)->second.insert(0, 1, 'Z');
        CAPTURE(row.id);
        const Faults faults = faultsOf(texts);
        REQUIRE_FALSE(faults.empty());
        CHECK(faults.front() == fault(row.id, "too long"));
    }
}

TEST_CASE("a text that is too long, one without its placeholder and one that is missing are found",
          "[game][menu][addon-page]") {
    Texts texts = longestTexts();
    texts.find(idOf(AddonPageWord::Title))->second += 'A';
    texts.insert_or_assign(idOf(AddonPageWord::Contents), "Word");
    texts.erase(idOf(AddonPageWord::Back));
    CHECK(faultsOf(texts) == Faults{fault(idOf(AddonPageWord::Title), "too long"),
                                    fault(idOf(AddonPageWord::Contents), "placeholders"),
                                    fault(idOf(AddonPageWord::Back), "missing")});
}

TEST_CASE("a text that is empty, not plain, wrongly filled or a legal id is found",
          "[game][menu][addon-page]") {
    const std::string title = idOf(AddonPageWord::Title);
    const std::string count = idOf(AddonPageWord::NotLoadedCount);
    CHECK(faultsOf(longestTextsWith(AddonPageWord::Title, "")) == Faults{fault(title, "missing")});
    for (const std::string_view text :
         {"Word\n", "Word\t", "Word\x7f", "W\xc3\xb6rd", "<Word", "Word>", "W & W"}) {
        CAPTURE(text);
        CHECK(faultsOf(longestTextsWith(AddonPageWord::Title, std::string(text))) ==
              Faults{fault(title, "not plain")});
    }
    for (const std::string_view text : {"Word {}", "Word {", "Word }", "Word {0}"}) {
        CAPTURE(text);
        CHECK(faultsOf(longestTextsWith(AddonPageWord::Title, std::string(text))) ==
              Faults{fault(title, "placeholders")});
    }
    for (const std::string_view text : {"Word", "Word {} {}", "Word {0}", "Word {} }"}) {
        CAPTURE(text);
        CHECK(faultsOf(longestTextsWith(AddonPageWord::NotLoadedCount, std::string(text))) ==
              Faults{fault(count, "placeholders")});
    }
    CHECK(faultsOf(longestTextsWith(AddonPageWord::Title, "word")) ==
          Faults{fault(title, "could be an id")});
}

TEST_CASE("two states with one word, kinds that do not fit together and a strange id are found",
          "[game][menu][addon-page]") {
    Texts texts = longestTexts();
    texts.insert_or_assign(idOf(AddonPageWord::Stopped),
                           std::string(textOf(texts, idOf(AddonPageWord::Mounted))));
    CHECK(faultsOf(texts) ==
          Faults{fault(idOf(AddonPageWord::Stopped), "the word of another state")});

    const std::string longKind(AddonPageLimits::kLongestKindWord + 1, 'K');
    CHECK(faultsOf(longestTextsWith(AddonPageWord::RoomPresetKind, longKind)) ==
          Faults{fault(idOf(AddonPageWord::RoomPresetKind), "too long"),
                 fault(idOf(AddonPageWord::Contents), "too long with both kinds")});

    texts = longestTexts();
    texts.emplace("addons.unknown", "Word");
    CHECK(faultsOf(texts) == Faults{fault("addons.unknown", "not a word of the page")});
}
