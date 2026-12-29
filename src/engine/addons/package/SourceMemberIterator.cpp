#include "engine/addons/package/SourceMemberIterator.h"

#include <array>
#include <utility>

namespace gdl {

namespace {

bool standsBefore(const CheckedBytesProxy& text, const SourceMember& left,
                  const SourceMember& right) {
    if (left.number != right.number) {
        return left.number < right.number;
    }
    if (!left.text.has_value() || !right.text.has_value()) {
        return left.text.has_value() && !right.text.has_value();
    }
    return comesBefore(JsonTextIterator(text, *left.text), JsonTextIterator(text, *right.text));
}

} // namespace

JsonKeyRow JsonKeyRow::of(const KindField& field) noexcept {
    return JsonKeyRow{.key = field.key,
                      .required = field.required,
                      .firstLevel = field.firstLevel,
                      .emptyMark = field.emptyMark,
                      .isMap = field.form == KindFieldForm::LevelMap};
}

std::optional<usize> JsonRecordShape::rowOf(const JsonTextIterator& key) const {
    usize index = 0;
    for (const JsonKeyRow& row : rows) {
        if (spells(key, row.key)) {
            return index;
        }
        ++index;
    }
    return std::nullopt;
}

SourceMemberIterator SourceMemberIterator::overRecord(const CheckedBytesProxy& text,
                                                      JsonTokenIterator& tokens,
                                                      const JsonRecordShape& shape) {
    SourceMemberIterator members;
    std::array<bool, kMostRecordRows> met{};
    while (const std::optional<JsonText> key = tokens.nextKey()) {
        const std::optional<usize> row = shape.rowOf(JsonTextIterator(text, *key));
        if (row.has_value() && !met.at(*row)) {
            met.at(*row) = true;
            members.m_members.push_back(
                SourceMember{.number = *row, .text = key, .value = tokens.bookmark()});
            members.settleLast(text);
        }
        tokens.passValue();
    }
    members.m_closing = tokens.bookmark();
    return members;
}

SourceMemberIterator SourceMemberIterator::overMap(const CheckedBytesProxy& text,
                                                   JsonTokenIterator& tokens, usize mostKeys) {
    SourceMemberIterator members;
    while (const std::optional<JsonText> key = tokens.nextKey()) {
        const SourceMember member{.text = key, .value = tokens.bookmark()};
        if (!members.holdsText(text, *key)) {
            members.keepSmallest(text, member, mostKeys + 1);
        } else if (members.m_repeats.size() <= mostKeys) {
            members.m_repeats.push_back(member);
        }
        tokens.passValue();
    }
    members.numberInOrder();
    members.m_closing = tokens.bookmark();
    return members;
}

SourceMemberIterator SourceMemberIterator::overSet(const CheckedBytesProxy& text,
                                                   JsonTokenIterator& tokens) {
    SourceMemberIterator members;
    while (tokens.nextElement()) {
        SourceMember member{.value = tokens.bookmark()};
        const usize depth = member.value.depth;
        const std::optional<JsonText> string = tokens.nextString(depth);
        if (tokens.bookmark().depth == depth) {
            member.text = string;
        }
        while (tokens.nextString(depth).has_value()) {
        }
        members.keepSmallest(text, member, kMostSetElements + 1);
    }
    members.numberInOrder();
    members.m_closing = tokens.bookmark();
    return members;
}

std::optional<SourceMember> SourceMemberIterator::peek() const {
    if (m_next == m_members.size()) {
        return std::nullopt;
    }
    return m_members.at(m_next);
}

std::optional<SourceMember> SourceMemberIterator::next() {
    const std::optional<SourceMember> member = peek();
    m_next += member.has_value() ? 1 : 0;
    return member;
}

const std::vector<SourceMember>& SourceMemberIterator::repeats() const noexcept {
    return m_repeats;
}

const JsonBookmark& SourceMemberIterator::closing() const noexcept {
    return m_closing;
}

bool SourceMemberIterator::leavesSomeOut() const noexcept {
    return m_leavesSomeOut;
}

void SourceMemberIterator::keepSmallest(const CheckedBytesProxy& text, const SourceMember& member,
                                        usize most) {
    if (m_members.size() < most) {
        m_members.push_back(member);
        settleLast(text);
        return;
    }
    m_leavesSomeOut = true;
    SourceMember& last = m_members.at(most - 1);
    if (standsBefore(text, member, last)) {
        last = member;
        settleLast(text);
    }
}

void SourceMemberIterator::settleLast(const CheckedBytesProxy& text) {
    for (usize at = m_members.size() - 1; at > 0; --at) {
        SourceMember& moved = m_members.at(at);
        SourceMember& before = m_members.at(at - 1);
        if (!standsBefore(text, moved, before)) {
            return;
        }
        std::swap(moved, before);
    }
}

bool SourceMemberIterator::holdsText(const CheckedBytesProxy& text, const JsonText& sought) const {
    bool holds = false;
    for (const SourceMember& member : m_members) {
        holds = holds || (member.text.has_value() && isSame(JsonTextIterator(text, *member.text),
                                                            JsonTextIterator(text, sought)));
    }
    return holds;
}

void SourceMemberIterator::numberInOrder() {
    usize number = 0;
    for (SourceMember& member : m_members) {
        member.number = number;
        ++number;
    }
}

} // namespace gdl
