#include "engine/addons/package/PackageMutationStrategy.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>
#include <vector>

#include "engine/addons/package/JsonLandmarkBuilder.h"
#include "engine/addons/package/PackageLimits.h"

#include "SyntheticBytes.h"

namespace gdl::test {

namespace {

using Bytes = std::vector<u8>;

constexpr usize kLongestRun = 64;
constexpr usize kEdge = PackageLimits::kChunkBytes;
constexpr usize kNearAnEdge = 8;
constexpr usize kFarthestToken = 48;
constexpr usize kShortestMovedToken = 2;
constexpr usize kShortestEscapedString = 4;
constexpr std::string_view kSummaryKey = R"("summary":")";
constexpr std::array<u8, 4> kStrikingBytes{0x00, 0x7F, 0x80, 0xFF};
constexpr std::string_view kStringCharacters = "abyz0189ABYZ-_. /#:\"\\\t\x7F\x80";

enum class MovedToken : u8 { Key, Escape, Number, End };

struct ClaimedNumber {
    usize offset = 0;
    usize width = 0;
    usize limit = 0;
};

struct PartText {
    usize record = 0;
    std::span<const u8> bytes;
    JsonLandmarks landmarks;
};

std::ptrdiff_t signedOf(usize value) {
    return static_cast<std::ptrdiff_t>(value);
}

std::span<const u8> bodyOf(const HostilePackage& package, usize record) {
    const HostilePackageRecord& part = package.records.at(record);
    return std::span(package.bytes).subspan(part.bodyOffset, part.bodyBytes);
}

PartText partTextOf(const HostilePackage& package, usize record) {
    const std::span<const u8> bytes = bodyOf(package, record);
    return {.record = record, .bytes = bytes, .landmarks = JsonLandmarkBuilder(bytes).build()};
}

PartText pickPartText(const HostilePackage& package, MutationDice& dice) {
    return partTextOf(package, dice.roll(package.records.size()));
}

template <typename Item> const Item& pickOf(const std::vector<Item>& items, MutationDice& dice) {
    return items.at(dice.roll(items.size()));
}

void append(Bytes& bytes, std::span<const u8> added) {
    bytes.insert(bytes.end(), added.begin(), added.end());
}

void rewrite(HostilePackage& package, usize record, const Bytes& body) {
    package.replaceBody(record, body);
    package.correctIndexSizes();
}

std::pair<usize, usize> pickTwo(usize count, MutationDice& dice) {
    const usize one = dice.roll(count);
    const usize other = (one + 1 + dice.roll(count - 1)) % count;
    return std::minmax({one, other});
}

JsonStretch pickRun(const HostilePackage& package, MutationDice& dice) {
    const usize begin = dice.roll(package.bytes.size());
    const usize most = std::min(kLongestRun, package.bytes.size() - begin);
    return {.begin = begin, .end = begin + dice.rollBetween(1, most)};
}

void flipBit(HostilePackage& package, MutationDice& dice) {
    u8& byte = package.bytes.at(dice.roll(package.bytes.size()));
    byte = static_cast<u8>(byte ^ (1U << dice.roll(8)));
}

void setByte(HostilePackage& package, MutationDice& dice) {
    u8& byte = package.bytes.at(dice.roll(package.bytes.size()));
    byte = kStrikingBytes.at(dice.roll(kStrikingBytes.size()));
}

void deleteRun(HostilePackage& package, MutationDice& dice) {
    const JsonStretch run = pickRun(package, dice);
    const auto first = package.bytes.begin();
    package.bytes.erase(first + signedOf(run.begin), first + signedOf(run.end));
}

void repeatRun(HostilePackage& package, MutationDice& dice) {
    const JsonStretch run = pickRun(package, dice);
    const auto first = package.bytes.begin();
    const Bytes copy(first + signedOf(run.begin), first + signedOf(run.end));
    package.bytes.insert(first + signedOf(run.end), copy.begin(), copy.end());
}

void cut(HostilePackage& package, MutationDice& dice) {
    package.bytes.resize(dice.roll(package.bytes.size()));
}

void appendBytes(HostilePackage& package, MutationDice& dice) {
    const usize count = dice.rollBetween(1, kLongestRun);
    for (usize added = 0; added < count; ++added) {
        package.bytes.push_back(static_cast<u8>(dice.roll(256)));
    }
}

ClaimedNumber pickClaimedNumber(const HostilePackage& package, MutationDice& dice) {
    const usize record = dice.roll(package.records.size());
    const HostilePackageRecord& part = package.records.at(record);
    const usize mostBodyBytes =
        record == 0 ? PackageLimits::kMostManifestBytes : PackageLimits::kMostDefinitionBytes;
    const std::array numbers{
        ClaimedNumber{.offset = package.partCountOffset,
                      .width = sizeof(u16),
                      .limit = PackageLimits::kMostParts},
        ClaimedNumber{.offset = package.indexBytesOffset,
                      .width = sizeof(u32),
                      .limit = PackageLimits::kMostIndexBytes},
        ClaimedNumber{.offset = part.nameLengthOffset,
                      .width = sizeof(u8),
                      .limit = PackageLimits::kLongestPartName},
        ClaimedNumber{.offset = part.sizeOffset, .width = sizeof(u32), .limit = mostBodyBytes},
    };
    return numbers.at(dice.roll(numbers.size()));
}

void overwriteNumber(HostilePackage& package, MutationDice& dice) {
    const ClaimedNumber number = pickClaimedNumber(package, dice);
    const std::array<usize, 8> values{0,
                                      1,
                                      number.limit - 1,
                                      number.limit,
                                      number.limit + 1,
                                      2'147'483'647,
                                      2'147'483'648,
                                      4'294'967'295};
    usize value = values.at(dice.roll(values.size()));
    for (u8& byte : fieldAt(package.bytes, number.offset, number.width)) {
        byte = static_cast<u8>(value & 0xFFU);
        value >>= 8U;
    }
}

void exchangeRecords(HostilePackage& package, MutationDice& dice) {
    const auto [one, other] = pickTwo(package.records.size(), dice);
    const std::span<const u8> bytes(package.bytes);
    const auto recordBytes = [&](usize record) {
        const HostilePackageRecord& part = package.records.at(record);
        const usize end = part.sizeOffset + sizeof(u32);
        return bytes.subspan(part.nameLengthOffset, end - part.nameLengthOffset);
    };
    Bytes index;
    for (usize record = 0; record < package.records.size(); ++record) {
        append(index, recordBytes(record == one ? other : record == other ? one : record));
    }
    std::ranges::copy(index,
                      package.bytes.begin() + signedOf(package.records.front().nameLengthOffset));
}

void replaceBodyByAnother(HostilePackage& package, MutationDice& dice) {
    const usize replaced = dice.roll(package.records.size());
    const usize other =
        (replaced + 1 + dice.roll(package.records.size() - 1)) % package.records.size();
    const std::span<const u8> body = bodyOf(package, other);
    package.replaceBody(replaced, Bytes(body.begin(), body.end()));
}

void exchangeMembers(HostilePackage& package, MutationDice& dice) {
    PartText text = pickPartText(package, dice);
    std::erase_if(text.landmarks.objects, [](const auto& members) { return members.size() < 2; });
    const std::vector<JsonStretch>& members = pickOf(text.landmarks.objects, dice);
    const auto [one, other] = pickTwo(members.size(), dice);
    const JsonStretch early = members.at(one);
    const JsonStretch late = members.at(other);
    Bytes body;
    append(body, text.bytes.first(early.begin));
    append(body, text.bytes.subspan(late.begin, late.size()));
    append(body, text.bytes.subspan(early.end, late.begin - early.end));
    append(body, text.bytes.subspan(early.begin, early.size()));
    append(body, text.bytes.subspan(late.end));
    rewrite(package, text.record, body);
}

void repeatMember(HostilePackage& package, MutationDice& dice) {
    PartText text = pickPartText(package, dice);
    std::erase_if(text.landmarks.objects, [](const auto& members) { return members.empty(); });
    const JsonStretch member = pickOf(pickOf(text.landmarks.objects, dice), dice);
    Bytes body;
    append(body, text.bytes.first(member.end));
    body.push_back(',');
    append(body, text.bytes.subspan(member.begin));
    rewrite(package, text.record, body);
}

void alterDigit(HostilePackage& package, MutationDice& dice) {
    const PartText text = pickPartText(package, dice);
    const JsonStretch number = pickOf(text.landmarks.numbers, dice);
    std::vector<usize> digits;
    for (usize place = number.begin; place < number.end; ++place) {
        if (text.bytes[place] >= '0' && text.bytes[place] <= '9') {
            digits.push_back(place);
        }
    }
    Bytes body(text.bytes.begin(), text.bytes.end());
    u8& digit = body.at(pickOf(digits, dice));
    digit = static_cast<u8>('0' + ((digit - '0' + dice.rollBetween(1, 9)) % 10));
    rewrite(package, text.record, body);
}

void insertSpace(HostilePackage& package, MutationDice& dice) {
    const usize record = dice.roll(package.records.size());
    const std::span<const u8> text = bodyOf(package, record);
    Bytes body(text.begin(), text.end());
    body.insert(body.begin() + signedOf(dice.roll(body.size() + 1)), ' ');
    rewrite(package, record, body);
}

void alterCharacter(HostilePackage& package, MutationDice& dice) {
    const PartText text = pickPartText(package, dice);
    const JsonStretch string = pickOf(text.landmarks.strings, dice);
    Bytes body(text.bytes.begin(), text.bytes.end());
    u8& character = body.at(string.begin + dice.roll(string.size()));
    character = static_cast<u8>(kStringCharacters.at(dice.roll(kStringCharacters.size())));
    rewrite(package, text.record, body);
}

usize edgesOf(const HostilePackage& package) {
    return (package.bytes.size() - 1) / kEdge;
}

usize pickEdge(const HostilePackage& package, MutationDice& dice) {
    return kEdge * dice.rollBetween(1, edgesOf(package));
}

void alterByteAtAnEdge(HostilePackage& package, MutationDice& dice) {
    const usize edge = pickEdge(package, dice);
    u8& byte = package.bytes.at(edge - kNearAnEdge + dice.roll(2 * kNearAnEdge));
    byte = static_cast<u8>(byte ^ dice.rollBetween(1, 255));
}

std::vector<JsonStretch> tokensNear(const HostilePackage& package, usize edge, MovedToken kind) {
    const auto holdsTheEdge = [edge](const HostilePackageRecord& part) {
        return part.bodyOffset <= edge && edge < part.bodyOffset + part.bodyBytes;
    };
    const auto part = std::ranges::find_if(package.records, holdsTheEdge);
    if (part == package.records.end()) {
        throw std::logic_error("no part lies across the edge of the window");
    }
    const auto record = static_cast<usize>(part - package.records.begin());
    const JsonLandmarks landmarks = partTextOf(package, record).landmarks;
    const std::vector<JsonStretch>& tokens = kind == MovedToken::Key      ? landmarks.keys
                                             : kind == MovedToken::Number ? landmarks.numbers
                                                                          : landmarks.strings;
    const usize shortest =
        kind == MovedToken::Escape ? kShortestEscapedString : kShortestMovedToken;
    std::vector<JsonStretch> near;
    for (const JsonStretch& token : tokens) {
        const JsonStretch placed{.begin = part->bodyOffset + token.begin,
                                 .end = part->bodyOffset + token.end};
        if (token.size() >= shortest && placed.begin + kFarthestToken >= edge &&
            placed.begin <= edge + kFarthestToken) {
            near.push_back(placed);
        }
    }
    return near;
}

void shiftTheDefinitions(HostilePackage& package, usize from, usize to) {
    const std::span<const u8> manifest = bodyOf(package, 0);
    const auto key = std::ranges::search(manifest, kSummaryKey, {}, {},
                                         [](char character) { return static_cast<u8>(character); });
    if (key.empty()) {
        throw std::logic_error("the package has no summary that can make room");
    }
    Bytes body(manifest.begin(), key.end());
    if (from < to) {
        body.insert(body.end(), to - from, *key.end());
        body.insert(body.end(), key.end(), manifest.end());
    } else {
        body.insert(body.end(), key.end() + signedOf(from - to), manifest.end());
    }
    rewrite(package, 0, body);
}

void moveTokenAcrossAnEdge(HostilePackage& package, MutationDice& dice) {
    const usize edge = pickEdge(package, dice);
    const auto kind = static_cast<MovedToken>(dice.roll(static_cast<usize>(MovedToken::End)));
    const JsonStretch token = pickOf(tokensNear(package, edge, kind), dice);
    const usize before = dice.rollBetween(1, token.size() - 1);
    shiftTheDefinitions(package, token.begin, edge - before);
    if (kind == MovedToken::Escape) {
        package.bytes.at(edge - 1) = '\\';
        package.bytes.at(edge) = dice.roll(2) == 0 ? '"' : '\\';
    }
}

constexpr std::array kMutations{
    PackageMutationStrategy{.name = "flip-bit", .weight = 2, .change = flipBit},
    PackageMutationStrategy{.name = "set-byte", .weight = 2, .change = setByte},
    PackageMutationStrategy{.name = "delete-run", .weight = 1, .change = deleteRun},
    PackageMutationStrategy{.name = "repeat-run", .weight = 1, .change = repeatRun},
    PackageMutationStrategy{.name = "cut", .weight = 1, .change = cut},
    PackageMutationStrategy{.name = "append-bytes", .weight = 1, .change = appendBytes},
    PackageMutationStrategy{.name = "overwrite-number",
                            .group = MutationGroup::Structural,
                            .weight = 4,
                            .change = overwriteNumber},
    PackageMutationStrategy{.name = "exchange-records",
                            .group = MutationGroup::Structural,
                            .weight = 2,
                            .leastParts = 2,
                            .change = exchangeRecords},
    PackageMutationStrategy{.name = "replace-body",
                            .group = MutationGroup::Structural,
                            .weight = 2,
                            .leastParts = 2,
                            .change = replaceBodyByAnother},
    PackageMutationStrategy{.name = "exchange-members",
                            .group = MutationGroup::Deep,
                            .weight = 3,
                            .change = exchangeMembers},
    PackageMutationStrategy{
        .name = "repeat-member", .group = MutationGroup::Deep, .weight = 3, .change = repeatMember},
    PackageMutationStrategy{
        .name = "alter-digit", .group = MutationGroup::Deep, .weight = 4, .change = alterDigit},
    PackageMutationStrategy{
        .name = "insert-space", .group = MutationGroup::Deep, .weight = 2, .change = insertSpace},
    PackageMutationStrategy{.name = "alter-character",
                            .group = MutationGroup::Deep,
                            .weight = 4,
                            .change = alterCharacter},
    PackageMutationStrategy{.name = "alter-byte-at-an-edge",
                            .group = MutationGroup::Edge,
                            .weight = 16,
                            .change = alterByteAtAnEdge},
    PackageMutationStrategy{.name = "move-token-across-an-edge",
                            .group = MutationGroup::Edge,
                            .weight = 16,
                            .change = moveTokenAcrossAnEdge},
};

} // namespace

usize MutationDice::roll(usize sides) {
    if (sides == 0) {
        throw std::logic_error("a mutation has nothing to choose from");
    }
    return m_generator() % sides;
}

usize MutationDice::rollBetween(usize least, usize most) {
    return least + roll(most - least + 1);
}

bool PackageMutationStrategy::suits(const HostilePackage& package) const {
    return package.records.size() >= leastParts &&
           (group != MutationGroup::Edge || edgesOf(package) != 0);
}

std::span<const PackageMutationStrategy> PackageMutationStrategy::all() {
    return kMutations;
}

const PackageMutationStrategy& PackageMutationStrategy::named(std::string_view name) {
    const std::span<const PackageMutationStrategy> mutations = all();
    const auto found = std::ranges::find(mutations, name, &PackageMutationStrategy::name);
    if (found == mutations.end()) {
        throw std::logic_error("no mutation has this name");
    }
    return *found;
}

const PackageMutationStrategy& PackageMutationStrategy::pickedFor(const HostilePackage& package,
                                                                  MutationDice& dice) {
    usize weights = 0;
    for (const PackageMutationStrategy& mutation : kMutations) {
        weights += mutation.suits(package) ? mutation.weight : 0;
    }
    usize rolled = dice.roll(weights);
    for (const PackageMutationStrategy& mutation : kMutations) {
        const usize weight = mutation.suits(package) ? mutation.weight : 0;
        if (rolled < weight) {
            return mutation;
        }
        rolled -= weight;
    }
    throw std::logic_error("no mutation suits the package");
}

} // namespace gdl::test
