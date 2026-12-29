#include <algorithm>
#include <bit>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/JsonLandmarkBuilder.h"
#include "engine/addons/package/MutationBaseFactory.h"
#include "engine/addons/package/PackageMutationStrategy.h"
#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"

#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::HostilePackage;
using test::JsonStretch;
using test::MutationBaseFactory;
using test::MutationDice;
using test::MutationGroup;
using test::PackageMutationStrategy;

namespace {

using Bytes = std::vector<u8>;
using Texts = std::set<std::string>;
using Values = std::set<usize>;

constexpr u32 kRolls = 1'000;
constexpr u32 kRollsOfTheLongBase = 200;
constexpr usize kEdge = 65'536;
constexpr usize kLongestRun = 64;

HostilePackage changed(const HostilePackage& base, std::string_view mutation, u32 seed) {
    HostilePackage package = base;
    MutationDice dice(seed);
    PackageMutationStrategy::named(mutation).change(package, dice);
    return package;
}

void forEachChange(const HostilePackage& base, std::string_view mutation,
                   const std::function<void(const Bytes&)>& check) {
    for (u32 seed = 0; seed < kRolls; ++seed) {
        CAPTURE(mutation, seed);
        check(changed(base, mutation, seed).bytes);
    }
}

usize commonBegin(const Bytes& one, const Bytes& other) {
    return static_cast<usize>(std::ranges::mismatch(one, other).in1 - one.begin());
}

usize commonEnd(const Bytes& one, const Bytes& other) {
    const auto backwards =
        std::ranges::mismatch(std::views::reverse(one), std::views::reverse(other));
    return static_cast<usize>(backwards.in1 - std::views::reverse(one).begin());
}

std::vector<usize> changedPlaces(const Bytes& base, const Bytes& mutant) {
    REQUIRE(base.size() == mutant.size());
    std::vector<usize> places;
    for (usize place = 0; place < base.size(); ++place) {
        if (base[place] != mutant[place]) {
            places.push_back(place);
        }
    }
    return places;
}

std::string bodyText(const HostilePackage& package, usize record) {
    const test::HostilePackageRecord& part = package.records.at(record);
    const std::span<const u8> body =
        std::span(package.bytes).subspan(part.bodyOffset, part.bodyBytes);
    return {body.begin(), body.end()};
}

bool sizesAreCorrect(const HostilePackage& package) {
    return std::ranges::all_of(package.records, [&package](const auto& record) {
        return readU32LE(package.bytes, record.sizeOffset) == record.bodyBytes;
    });
}

Texts textsAfter(std::string_view text, std::string_view mutation) {
    const HostilePackage base = test::HostilePackageBuilder().part("addon.json", text).build();
    Texts texts;
    for (u32 seed = 0; seed < kRolls; ++seed) {
        const HostilePackage package = changed(base, mutation, seed);
        CHECK(sizesAreCorrect(package));
        CHECK(package.records.front().bodyOffset + package.records.front().bodyBytes ==
              package.bytes.size());
        texts.insert(bodyText(package, 0));
    }
    return texts;
}

usize numberAt(const Bytes& bytes, usize offset, usize width) {
    usize number = 0;
    for (usize index = width; index > 0; --index) {
        number = (number << 8U) | bytes.at(offset + index - 1);
    }
    return number;
}

Values writtenValues(const HostilePackage& base, usize offset, usize width) {
    Values values;
    const usize kept = numberAt(base.bytes, offset, width);
    for (u32 seed = 0; seed < kRolls; ++seed) {
        const Bytes mutant = changed(base, "overwrite-number", seed).bytes;
        CHECK(mutant.size() == base.bytes.size());
        if (const usize value = numberAt(mutant, offset, width); value != kept) {
            values.insert(value);
        }
    }
    return values;
}

struct TokenAcrossAnEdge {
    std::string kind;
    usize edge = 0;
};

std::optional<TokenAcrossAnEdge> tokenAcrossAnEdge(const HostilePackage& package) {
    for (const usize edge : {kEdge, 2 * kEdge}) {
        const auto part = std::ranges::find_if(package.records, [edge](const auto& record) {
            return record.bodyOffset < edge && edge < record.bodyOffset + record.bodyBytes;
        });
        REQUIRE(part != package.records.end());
        if (package.bytes.at(edge - 1) == '\\') {
            return TokenAcrossAnEdge{.kind = "escape", .edge = edge};
        }
        const std::string text =
            bodyText(package, static_cast<usize>(part - package.records.begin()));
        const Bytes bytes(text.begin(), text.end());
        const test::JsonLandmarks landmarks = test::JsonLandmarkBuilder(bytes).build();
        const auto liesAcross = [&](const JsonStretch& token) {
            const usize begin = part->bodyOffset + token.begin;
            return begin < edge && edge < begin + token.size();
        };
        if (std::ranges::any_of(landmarks.numbers, liesAcross)) {
            return TokenAcrossAnEdge{.kind = "number", .edge = edge};
        }
        if (std::ranges::any_of(landmarks.keys, liesAcross)) {
            return TokenAcrossAnEdge{.kind = "key", .edge = edge};
        }
    }
    return std::nullopt;
}

} // namespace

TEST_CASE("the dice of the mutations roll the engine's numbers by their remainder",
          "[addons][package][mutation]") {
    Mt19937 numbers(9);
    MutationDice dice(9);
    CHECK(dice.roll(1'000) == numbers() % 1'000);
    CHECK(dice.rollBetween(5, 7) == 5 + (numbers() % 3));
    CHECK(dice.rollBetween(4, 4) == 4);
    CHECK_THROWS_AS(dice.roll(0), std::logic_error);
}

TEST_CASE("a flipped bit changes one bit of one byte", "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    forEachChange(base, "flip-bit", [&base](const Bytes& mutant) {
        const std::vector<usize> places = changedPlaces(base.bytes, mutant);
        REQUIRE(places.size() == 1);
        const auto change =
            static_cast<u8>(base.bytes.at(places.front()) ^ mutant.at(places.front()));
        CHECK(std::has_single_bit(change));
    });
}

TEST_CASE("a set byte takes one of the four striking values", "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    std::set<u8> values;
    forEachChange(base, "set-byte", [&](const Bytes& mutant) {
        const std::vector<usize> places = changedPlaces(base.bytes, mutant);
        CHECK(places.size() <= 1);
        for (const usize place : places) {
            values.insert(mutant.at(place));
        }
    });
    CHECK(values == std::set<u8>{0x00, 0x7F, 0x80, 0xFF});
}

TEST_CASE("a deleted run is missing and all bytes around it stay", "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    Values lengths;
    forEachChange(base, "delete-run", [&](const Bytes& mutant) {
        REQUIRE(mutant.size() < base.bytes.size());
        lengths.insert(base.bytes.size() - mutant.size());
        CHECK(commonBegin(base.bytes, mutant) + commonEnd(base.bytes, mutant) >= mutant.size());
    });
    CHECK(*lengths.begin() == 1);
    CHECK(*lengths.rbegin() == kLongestRun);
}

TEST_CASE("a repeated run stands twice and all bytes around it stay",
          "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    Values lengths;
    forEachChange(base, "repeat-run", [&](const Bytes& mutant) {
        REQUIRE(mutant.size() > base.bytes.size());
        const usize length = mutant.size() - base.bytes.size();
        lengths.insert(length);
        const usize begin = commonBegin(base.bytes, mutant);
        CHECK(begin + commonEnd(base.bytes, mutant) >= base.bytes.size());
        REQUIRE(begin >= length);
        REQUIRE(begin + length <= mutant.size());
        const std::span<const u8> all(mutant);
        CHECK(std::ranges::equal(all.subspan(begin - length, length), all.subspan(begin, length)));
    });
    CHECK(*lengths.begin() == 1);
    CHECK(*lengths.rbegin() == kLongestRun);
}

TEST_CASE("a cut package is a shorter beginning and one with appended bytes a longer whole",
          "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    Values lengths;
    forEachChange(base, "cut", [&](const Bytes& mutant) {
        CHECK(mutant.size() < base.bytes.size());
        CHECK(commonBegin(base.bytes, mutant) == mutant.size());
        lengths.insert(mutant.size());
    });
    CHECK(lengths.size() > kRolls / 3);
    lengths.clear();
    forEachChange(base, "append-bytes", [&](const Bytes& mutant) {
        REQUIRE(mutant.size() > base.bytes.size());
        CHECK(commonBegin(base.bytes, mutant) == base.bytes.size());
        lengths.insert(mutant.size() - base.bytes.size());
    });
    CHECK(*lengths.begin() == 1);
    CHECK(*lengths.rbegin() == kLongestRun);
}

TEST_CASE("each claimed number is overwritten by its limits and by the greatest numbers",
          "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    const Values parts{0, 1, 255, 256, 257, 65'535};
    const Values nameBytes{0, 1, 63, 64, 65, 255};
    CHECK(writtenValues(base, base.partCountOffset, 2) == parts);
    CHECK(writtenValues(base, base.indexBytesOffset, 4) ==
          Values{0, 1, 17'609, 17'610, 17'611, 2'147'483'647, 2'147'483'648, 4'294'967'295});
    for (usize record = 0; record < base.records.size(); ++record) {
        CAPTURE(record);
        const usize limit = record == 0 ? 32'768 : 1'048'576;
        CHECK(writtenValues(base, base.records.at(record).nameLengthOffset, 1) == nameBytes);
        CHECK(
            writtenValues(base, base.records.at(record).sizeOffset, 4) ==
            Values{0, 1, limit - 1, limit, limit + 1, 2'147'483'647, 2'147'483'648, 4'294'967'295});
    }
}

TEST_CASE("an overwritten number changes no byte outside its field",
          "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    forEachChange(base, "overwrite-number", [&base](const Bytes& mutant) {
        const std::vector<usize> places = changedPlaces(base.bytes, mutant);
        REQUIRE_FALSE(places.empty());
        CHECK(places.back() - places.front() < sizeof(u32));
        CHECK(places.back() < base.records.front().bodyOffset);
        for (const test::HostilePackageRecord& record : base.records) {
            CHECK((places.back() < record.nameOffset || places.front() >= record.sizeOffset));
        }
    });
}

TEST_CASE("two exchanged records change their places in the index and nothing else",
          "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    const std::string all(base.bytes.begin(), base.bytes.end());
    const auto record = [&](usize index) {
        const test::HostilePackageRecord& part = base.records.at(index);
        return all.substr(part.nameLengthOffset, part.sizeOffset + 4 - part.nameLengthOffset);
    };
    const auto withOrder = [&](usize first, usize second, usize third) {
        return all.substr(0, base.records.front().nameLengthOffset) + record(first) +
               record(second) + record(third) + all.substr(base.records.front().bodyOffset);
    };
    Texts seen;
    forEachChange(base, "exchange-records", [&seen](const Bytes& mutant) {
        seen.insert(std::string(mutant.begin(), mutant.end()));
    });
    CHECK(seen == Texts{withOrder(1, 0, 2), withOrder(2, 1, 0), withOrder(0, 2, 1)});
}

TEST_CASE("the bytes of one part take the place of another's and the index stays as it is",
          "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    const std::string head(base.bytes.begin(),
                           base.bytes.begin() +
                               static_cast<std::ptrdiff_t>(base.records.front().bodyOffset));
    Texts expected;
    for (usize replaced = 0; replaced < 3; ++replaced) {
        for (usize other = 0; other < 3; ++other) {
            std::string text = head;
            for (usize part = 0; part < 3; ++part) {
                text += bodyText(base, part == replaced ? other : part);
            }
            if (other != replaced) {
                expected.insert(text);
            }
        }
    }
    Texts seen;
    forEachChange(base, "replace-body", [&seen](const Bytes& mutant) {
        seen.insert(std::string(mutant.begin(), mutant.end()));
    });
    CHECK(expected.size() == 6);
    CHECK(seen == expected);
}

TEST_CASE("any two members of one object are exchanged", "[addons][package][mutation]") {
    CHECK(textsAfter(R"({"a":1,"b":[2],"c":{"d":3,"e":4},"f":{},"g":{"h":5}})", "exchange-members")
              .size() == 11);
    CHECK(textsAfter(R"({"a":1,"b":[2],"c":{"d":3,"e":4}})", "exchange-members") ==
          Texts{
              R"({"b":[2],"a":1,"c":{"d":3,"e":4}})",
              R"({"c":{"d":3,"e":4},"b":[2],"a":1})",
              R"({"a":1,"c":{"d":3,"e":4},"b":[2]})",
              R"({"a":1,"b":[2],"c":{"e":4,"d":3}})",
          });
}

TEST_CASE("any member of any object is repeated", "[addons][package][mutation]") {
    CHECK(textsAfter(R"({"a":1,"b":{"c":2},"d":{}})", "repeat-member") ==
          Texts{
              R"({"a":1,"a":1,"b":{"c":2},"d":{}})",
              R"({"a":1,"b":{"c":2},"b":{"c":2},"d":{}})",
              R"({"a":1,"b":{"c":2,"c":2},"d":{}})",
              R"({"a":1,"b":{"c":2},"d":{},"d":{}})",
          });
}

TEST_CASE("each digit of a number is altered into each other digit",
          "[addons][package][mutation]") {
    Texts expected;
    for (const char digit : std::string_view("0123456789")) {
        expected.insert(std::format(R"({{"a1":-{},"b":2.5}})", digit));
        expected.insert(std::format(R"({{"a1":-7,"b":{}.5}})", digit));
        expected.insert(std::format(R"({{"a1":-7,"b":2.{}}})", digit));
    }
    expected.erase(R"({"a1":-7,"b":2.5})");
    CHECK(expected.size() == 27);
    CHECK(textsAfter(R"({"a1":-7,"b":2.5})", "alter-digit") == expected);
}

TEST_CASE("a space is inserted at any place of the text", "[addons][package][mutation]") {
    CHECK(textsAfter(R"({"a":1})", "insert-space") ==
          Texts{R"( {"a":1})", R"({ "a":1})", R"({" a":1})", R"({"a ":1})", R"({"a" :1})",
                R"({"a": 1})", R"({"a":1 })", R"({"a":1} )"});
}

TEST_CASE("each character of a string is altered and nothing outside a string",
          "[addons][package][mutation]") {
    constexpr std::string_view kText = R"({"ab":"c","d":1})";
    std::set<usize> places;
    Texts characters;
    for (const std::string& text : textsAfter(kText, "alter-character")) {
        CAPTURE(text);
        REQUIRE(text.size() == kText.size());
        usize changes = 0;
        for (usize place = 0; place < text.size(); ++place) {
            if (text[place] != kText[place]) {
                ++changes;
                places.insert(place);
                characters.insert(text.substr(place, 1));
            }
        }
        CHECK(changes <= 1);
    }
    CHECK(places == std::set<usize>{2, 3, 7, 11});
    for (const char* character : {"z", "0", "A", "-", " ", "#", ":", "\"", "\\", "\t", "\x80"}) {
        CAPTURE(character);
        CHECK(characters.contains(character));
    }
}

TEST_CASE("the deep changes keep the sizes of a package of several parts true",
          "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::twoDefinitions();
    usize deep = 0;
    for (const PackageMutationStrategy& mutation : PackageMutationStrategy::all()) {
        if (mutation.group != MutationGroup::Deep) {
            continue;
        }
        ++deep;
        std::set<usize> records;
        for (u32 seed = 0; seed < kRolls; ++seed) {
            CAPTURE(mutation.name, seed);
            const HostilePackage package = changed(base, mutation.name, seed);
            CHECK(sizesAreCorrect(package));
            for (usize record = 0; record < base.records.size(); ++record) {
                if (bodyText(package, record) != bodyText(base, record)) {
                    records.insert(record);
                }
            }
        }
        CHECK(records == std::set<usize>{0, 1, 2});
    }
    CHECK(deep == 5);
}

TEST_CASE("a byte within eight bytes of an edge is altered", "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::longDefinitions();
    std::set<usize> places;
    for (u32 seed = 0; seed < kRollsOfTheLongBase; ++seed) {
        const std::vector<usize> changes =
            changedPlaces(base.bytes, changed(base, "alter-byte-at-an-edge", seed).bytes);
        REQUIRE(changes.size() == 1);
        places.insert(changes.front());
    }
    std::set<usize> expected;
    for (const usize edge : {kEdge, 2 * kEdge}) {
        for (usize place = edge - 8; place < edge + 8; ++place) {
            expected.insert(place);
        }
    }
    CHECK(places == expected);
}

TEST_CASE("a key, an escape or a number is moved across each edge and the package stays whole",
          "[addons][package][mutation]") {
    const HostilePackage base = MutationBaseFactory::longDefinitions();
    std::set<std::string> seen;
    for (u32 seed = 0; seed < kRollsOfTheLongBase / 4; ++seed) {
        CAPTURE(seed);
        const HostilePackage package = changed(base, "move-token-across-an-edge", seed);
        CHECK(sizesAreCorrect(package));
        const std::optional<TokenAcrossAnEdge> token = tokenAcrossAnEdge(package);
        REQUIRE(token.has_value());
        seen.insert(std::format("{} {}", token->kind, token->edge / kEdge));
        CHECK(test::BuiltManifestFacade::intakeOf(package.bytes, test::GameTablesFactory::create())
                  .accepted.has_value() == (token->kind != "escape"));
    }
    CHECK(seen ==
          std::set<std::string>{"escape 1", "escape 2", "key 1", "key 2", "number 1", "number 2"});
}

TEST_CASE("a token is moved only in a package with a summary and a part at the edge",
          "[addons][package][mutation]") {
    HostilePackage none = MutationBaseFactory::longDefinitions();
    none.bytes.at(none.records.front().bodyOffset + bodyText(none, 0).find("summary")) = 'S';
    CHECK_THROWS_AS(changed(none, "move-token-across-an-edge", 1), std::logic_error);
    HostilePackage trailing = MutationBaseFactory::twoDefinitions();
    trailing.bytes.resize(kEdge + 100);
    CHECK_THROWS_AS(changed(trailing, "move-token-across-an-edge", 1), std::logic_error);
}

TEST_CASE("half of the weights are those of the edges and each name stands once",
          "[addons][package][mutation]") {
    u32 edges = 0;
    u32 others = 0;
    std::set<std::string_view> names;
    for (const PackageMutationStrategy& mutation : PackageMutationStrategy::all()) {
        CAPTURE(mutation.name);
        CHECK(mutation.weight > 0);
        (mutation.group == MutationGroup::Edge ? edges : others) += mutation.weight;
        names.insert(mutation.name);
        CHECK(&PackageMutationStrategy::named(mutation.name) == &mutation);
    }
    CHECK(edges == others);
    CHECK(names.size() == 16);
    CHECK(PackageMutationStrategy::all().size() == 16);
    CHECK_THROWS_AS(PackageMutationStrategy::named("none"), std::logic_error);
}

TEST_CASE("each package gets every change that suits it and no other",
          "[addons][package][mutation]") {
    const auto pickedFor = [](const HostilePackage& package) {
        std::set<std::string_view> names;
        for (u32 seed = 0; seed < kRolls; ++seed) {
            MutationDice dice(seed);
            names.insert(PackageMutationStrategy::pickedFor(package, dice).name);
        }
        return names;
    };
    std::set<std::string_view> all;
    for (const PackageMutationStrategy& mutation : PackageMutationStrategy::all()) {
        all.insert(mutation.name);
    }
    CHECK(pickedFor(MutationBaseFactory::longDefinitions()) == all);
    all.erase("alter-byte-at-an-edge");
    all.erase("move-token-across-an-edge");
    CHECK(pickedFor(MutationBaseFactory::twoDefinitions()) == all);
    all.erase("exchange-records");
    all.erase("replace-body");
    CHECK(pickedFor(MutationBaseFactory::smallest()) == all);
}
