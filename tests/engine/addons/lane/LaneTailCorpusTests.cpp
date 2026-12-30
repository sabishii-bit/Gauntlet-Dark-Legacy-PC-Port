#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/lane/LaneTail.h"
#include "engine/addons/lane/LaneTailBuilder.h"
#include "engine/addons/lane/LaneTailCorpusFactory.h"
#include "engine/addons/lane/LaneTailFormatBuilder.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::LaneTailCorpusFactory;
using test::LaneTailFormatBuilder;
using test::MalformedLaneTail;
using test::SoundLaneTail;

namespace {

std::vector<std::string> none() {
    return {};
}

LaneTailReading readingOf(std::string_view line) {
    return LaneTailBuilder::read(LaneTailCorpusFactory::bytesOf(line));
}

} // namespace

TEST_CASE("each malformed tail is refused for its own reason", "[addons][lane]") {
    const std::vector<MalformedLaneTail> corpus = LaneTailCorpusFactory::malformed();
    CHECK(corpus.size() == 75);
    std::set<std::string_view> names;
    std::set<std::string_view> lines;
    for (const MalformedLaneTail& vector : corpus) {
        CAPTURE(vector.name, vector.line);
        names.insert(vector.name);
        lines.insert(vector.line);
        const LaneTailReading reading = readingOf(vector.line);
        CHECK(reading.fault != LaneTailFault::Internal);
        CHECK(reading.fault == vector.fault);
        CHECK(reading.tail == LaneTail{});
    }
    CHECK(names.size() == corpus.size());
    CHECK(lines.size() == corpus.size());
}

TEST_CASE("each fault of a tail has a vector, and each vector a fault", "[addons][lane]") {
    std::map<LaneTailFault, usize> vectors;
    for (const MalformedLaneTail& vector : LaneTailCorpusFactory::malformed()) {
        ++vectors[vector.fault];
    }
    CHECK_FALSE(vectors.contains(LaneTailFault::None));
    CHECK_FALSE(vectors.contains(LaneTailFault::Internal));
    for (auto fault = std::to_underlying(LaneTailFault::None) + 1;
         fault < std::to_underlying(LaneTailFault::Internal); ++fault) {
        CAPTURE(fault);
        CHECK(vectors.contains(static_cast<LaneTailFault>(fault)));
    }
    CHECK(vectors == std::map<LaneTailFault, usize>{{LaneTailFault::Length, 3},
                                                    {LaneTailFault::Head, 5},
                                                    {LaneTailFault::Words, 21},
                                                    {LaneTailFault::Spelling, 37},
                                                    {LaneTailFault::Bounds, 9}});
}

TEST_CASE("a sound tail gives its numbers", "[addons][lane]") {
    const std::vector<SoundLaneTail> corpus = LaneTailCorpusFactory::sound();
    CHECK(corpus.size() == 14);
    for (const SoundLaneTail& vector : corpus) {
        CAPTURE(vector.name, vector.line);
        const LaneTailReading reading = readingOf(vector.line);
        CHECK(reading.fault == LaneTailFault::None);
        CHECK(reading.tail == vector.tail);
        CHECK(LaneTailFormatBuilder::spells(vector.line, vector.tail));
    }
}

TEST_CASE("a tail that was cut short is refused or is another sound tail", "[addons][lane]") {
    const std::string longest = LaneTailCorpusFactory::longestFormedLine();
    REQUIRE(longest.size() == 121);
    std::map<usize, u16> serials;
    for (usize length = 0; length < longest.size(); ++length) {
        const std::string_view cut = std::string_view(longest).substr(0, length);
        CAPTURE(length);
        const LaneTailReading reading = readingOf(cut);
        CHECK(reading.fault != LaneTailFault::Internal);
        if (reading.fault == LaneTailFault::None) {
            CHECK(LaneTailFormatBuilder::spells(cut, reading.tail));
            serials.emplace(length, reading.tail.serial);
        }
    }
    CHECK(serials == std::map<usize, u16>{{117, 6}, {118, 65}, {119, 655}, {120, 6'553}});
}

TEST_CASE("a changed byte never gives a tail that spells otherwise", "[addons][lane]") {
    const std::string plain(LaneTailCorpusFactory::kPlainLine);
    REQUIRE(plain.size() == 57);
    usize unchanged = 0;
    std::vector<std::string> misread;
    for (usize place = 0; place < plain.size(); ++place) {
        std::string line = plain;
        for (u32 byte = 0; byte < 256; ++byte) {
            line.at(place) = static_cast<char>(static_cast<u8>(byte));
            const LaneTailReading reading = readingOf(line);
            const bool accepted = reading.fault == LaneTailFault::None;
            if (reading.fault == LaneTailFault::Internal ||
                (accepted && !LaneTailFormatBuilder::spells(line, reading.tail))) {
                misread.push_back(line);
            }
            unchanged += accepted && line == plain ? 1U : 0U;
        }
    }
    CHECK(misread == none());
    CHECK(unchanged == plain.size());
}

TEST_CASE("reading a tail asks for no memory", "[addons][lane]") {
    std::vector<std::vector<u8>> lines{std::vector<u8>(4'096, 'A')};
    for (const MalformedLaneTail& vector : LaneTailCorpusFactory::malformed()) {
        lines.push_back(LaneTailCorpusFactory::bytesOf(vector.line));
    }
    for (const SoundLaneTail& vector : LaneTailCorpusFactory::sound()) {
        lines.push_back(LaneTailCorpusFactory::bytesOf(vector.line));
    }
    CHECK(lines.size() == 90);
    usize accepted = 0;
    test::AllocationLedgerObserver ledger;
    for (const std::vector<u8>& line : lines) {
        accepted += LaneTailBuilder::read(line).fault == LaneTailFault::None ? 1U : 0U;
    }
    const test::AllocationAccount account = ledger.finish();
    CHECK(account.requests == 0);
    CHECK(accepted == 14);
}
