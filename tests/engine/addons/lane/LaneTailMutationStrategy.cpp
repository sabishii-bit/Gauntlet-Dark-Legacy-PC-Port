#include "engine/addons/lane/LaneTailMutationStrategy.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::test {

namespace {

constexpr std::string_view kAlphabet = " -0123456789ABYZabnpstwy";
constexpr std::array<std::string_view, 22> kBoundaryNumbers{
    "0",       "1",          "-1",         "7",          "8",         "255",
    "256",     "257",        "999",        "65535",      "65536",     "99999",
    "3599999", "3600000",    "655360000",  "-655360000", "655360001", "-655360001",
    "9999999", "2147483648", "4294967295", "4294967296"};

struct WordStretch {
    usize begin = 0;
    usize end = 0;
};

std::vector<WordStretch> wordsOf(std::string_view line) {
    std::vector<WordStretch> words;
    usize begin = 0;
    for (usize at = 0; at <= line.size(); ++at) {
        if (at == line.size() || line[at] == ' ') {
            words.push_back({.begin = begin, .end = at});
            begin = at + 1;
        }
    }
    return words;
}

std::string textOf(std::string_view line, const WordStretch& word) {
    return std::string(line.substr(word.begin, word.end - word.begin));
}

void replaceWord(std::string& line, const WordStretch& word, std::string_view text) {
    line.replace(word.begin, word.end - word.begin, text);
}

void flipBit(std::string& line, MutationDice& dice) {
    char& character = line.at(dice.roll(line.size()));
    character = static_cast<char>(static_cast<u8>(character) ^ (1U << dice.roll(8)));
}

void replaceByte(std::string& line, MutationDice& dice) {
    line.at(dice.roll(line.size())) = static_cast<char>(static_cast<u8>(dice.roll(256)));
}

void deleteByte(std::string& line, MutationDice& dice) {
    line.erase(dice.roll(line.size()), 1);
}

void doubleByte(std::string& line, MutationDice& dice) {
    const usize at = dice.roll(line.size());
    line.insert(at, 1, line.at(at));
}

void insertByte(std::string& line, MutationDice& dice) {
    const usize at = dice.roll(line.size() + 1);
    line.insert(at, 1, kAlphabet.at(dice.roll(kAlphabet.size())));
}

void exchangeWords(std::string& line, MutationDice& dice) {
    const std::vector<WordStretch> words = wordsOf(line);
    const usize one = dice.roll(words.size());
    const usize other = (one + 1 + dice.roll(words.size() - 1)) % words.size();
    const auto [early, late] = std::minmax({one, other});
    const std::string earlyText = textOf(line, words.at(early));
    const std::string lateText = textOf(line, words.at(late));
    replaceWord(line, words.at(late), earlyText);
    replaceWord(line, words.at(early), lateText);
}

void placeBoundaryNumber(std::string& line, MutationDice& dice) {
    const std::vector<WordStretch> words = wordsOf(line);
    const WordStretch word = words.at(dice.roll(words.size()));
    replaceWord(line, word, kBoundaryNumbers.at(dice.roll(kBoundaryNumbers.size())));
}

constexpr std::array kMutations{
    LaneTailMutationStrategy{.name = "flip-bit", .change = flipBit},
    LaneTailMutationStrategy{.name = "replace-byte", .change = replaceByte},
    LaneTailMutationStrategy{.name = "delete-byte", .change = deleteByte},
    LaneTailMutationStrategy{.name = "double-byte", .change = doubleByte},
    LaneTailMutationStrategy{.name = "insert-byte", .change = insertByte},
    LaneTailMutationStrategy{.name = "exchange-words", .change = exchangeWords},
    LaneTailMutationStrategy{.name = "place-boundary-number", .change = placeBoundaryNumber},
};

} // namespace

std::span<const LaneTailMutationStrategy> LaneTailMutationStrategy::all() {
    return kMutations;
}

std::span<const std::string_view> LaneTailMutationStrategy::boundaryNumbers() {
    return kBoundaryNumbers;
}

const LaneTailMutationStrategy& LaneTailMutationStrategy::named(std::string_view name) {
    const std::span<const LaneTailMutationStrategy> mutations = all();
    const auto found = std::ranges::find(mutations, name, &LaneTailMutationStrategy::name);
    if (found == mutations.end()) {
        throw std::logic_error("no change of a line has this name");
    }
    return *found;
}

const LaneTailMutationStrategy& LaneTailMutationStrategy::picked(MutationDice& dice) {
    return kMutations.at(dice.roll(kMutations.size()));
}

} // namespace gdl::test
