#include "engine/addons/package/NearestWordVisitor.h"

#include <array>

#include "engine/io/checked/CheckedLibrary.h" // IWYU pragma: keep

namespace gdl {

namespace {

constexpr usize kMostCandidates = 64;
constexpr usize kLongestCandidate = 32;
constexpr usize kFarthest = 2;

usize lesser(usize left, usize right) {
    return left < right ? left : right;
}

usize lengthDifference(std::string_view left, std::string_view right) {
    return left.size() < right.size() ? right.size() - left.size() : left.size() - right.size();
}

usize editDistance(std::string_view word, std::string_view candidate) {
    std::array<usize, kLongestCandidate + 1> row{};
    for (usize column = 0; column <= candidate.size(); ++column) {
        row.at(column) = column;
    }
    for (usize line = 0; line < word.size(); ++line) {
        usize diagonal = row.at(0);
        row.at(0) = line + 1;
        for (usize column = 0; column < candidate.size(); ++column) {
            const usize above = row.at(column + 1);
            const usize replaced = diagonal + (word.at(line) == candidate.at(column) ? 0 : 1);
            row.at(column + 1) = lesser(replaced, lesser(above, row.at(column)) + 1);
            diagonal = above;
        }
    }
    return row.at(candidate.size());
}

} // namespace

NearestWordVisitor::NearestWordVisitor(std::string_view word) noexcept
    : m_word(word), m_distance(kFarthest + 1) {}

void NearestWordVisitor::visit(std::string_view candidate) {
    if (m_visited == kMostCandidates) {
        return;
    }
    ++m_visited;
    if (candidate.size() > kLongestCandidate || lengthDifference(m_word, candidate) > kFarthest) {
        return;
    }
    const usize distance = editDistance(m_word, candidate);
    if (distance < m_distance || (distance == m_distance && candidate < m_nearest)) {
        m_nearest = candidate;
        m_distance = distance;
    }
}

std::optional<std::string_view> NearestWordVisitor::nearest() const noexcept {
    if (m_distance == 0 || m_distance > kFarthest) {
        return std::nullopt;
    }
    return m_nearest;
}

} // namespace gdl
