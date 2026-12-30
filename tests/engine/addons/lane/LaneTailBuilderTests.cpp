#include <format>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/lane/LaneTail.h"
#include "engine/addons/lane/LaneTailBuilder.h"
#include "engine/addons/lane/LaneTailCorpusFactory.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::LaneTailCorpusFactory;

namespace {

constexpr std::string_view kSoundTail = " at 1 -2 3 4 by 5 6 7";

LaneTailReading readingOf(std::string_view line) {
    return LaneTailBuilder::read(LaneTailCorpusFactory::bytesOf(line));
}

LaneTailFault faultOf(std::string_view line) {
    return readingOf(line).fault;
}

struct BrokenPromise {
    std::string_view name;
    void (*apply)(LaneTail&) = nullptr;
};

std::vector<BrokenPromise> brokenPromises() {
    return {
        {"x too great", [](LaneTail& it) { it.point[0] = 655'360'001; }},
        {"y too small", [](LaneTail& it) { it.point[1] = -655'360'001; }},
        {"z too great", [](LaneTail& it) { it.point[2] = 655'360'001; }},
        {"a yaw below 0", [](LaneTail& it) { it.yaw = -1; }},
        {"a whole turn", [](LaneTail& it) { it.yaw = 3'600'000; }},
        {"a ninth add-on", [](LaneTail& it) { it.addon = 8; }},
        {"a source too great", [](LaneTail& it) { it.source = 257; }},
        {"no words", [](LaneTail& it) { it.bodyLength = 6; }},
        {"words up to the end of the line", [](LaneTail& it) { it.bodyLength = 40; }},
    };
}

} // namespace

TEST_CASE("each number of a tail comes to its own place", "[addons][lane]") {
    const LaneTailReading reading = readingOf("spawn item LANTERN" + std::string(kSoundTail));
    CHECK(reading.fault == LaneTailFault::None);
    CHECK(
        reading.tail ==
        LaneTail{
            .point = {1, -2, 3}, .yaw = 4, .addon = 5, .source = 6, .serial = 7, .bodyLength = 18});
}

TEST_CASE("the first rule that a line breaks gives its fault", "[addons][lane]") {
    CHECK(faultOf(std::string(kLongestLine + 1, ' ')) == LaneTailFault::Length);
    CHECK(faultOf("give  item LANTERN at 01 0 0 0 by 0 0 0") == LaneTailFault::Head);
    CHECK(faultOf("spawn item  LANTERN at 01 0 0 0 by 0 0 0") == LaneTailFault::Words);
    CHECK(faultOf("spawn item LANTERN AT 01 0 0 0 by 0 0 8") == LaneTailFault::Words);
}

TEST_CASE("the first faulty number from the left gives the fault of a tail", "[addons][lane]") {
    CHECK(faultOf("spawn item LANTERN at 01 655360001 0 0 by 0 0 0") == LaneTailFault::Spelling);
    CHECK(faultOf("spawn item LANTERN at 655360001 01 0 0 by 0 0 0") == LaneTailFault::Bounds);
    CHECK(faultOf("spawn item LANTERN at 0 0 0 3600000 by 00 0 0") == LaneTailFault::Bounds);
    CHECK(faultOf("spawn item LANTERN at 0 0 0 0 by 0 256a 65536") == LaneTailFault::Spelling);
}

TEST_CASE("two to five words stand between spawn and at", "[addons][lane]") {
    std::string body = "spawn";
    for (usize words = 0; words <= 7; ++words) {
        CAPTURE(words);
        const LaneTailReading reading = readingOf(body + std::string(kSoundTail));
        const bool sound = words >= 2 && words <= 5;
        CHECK(reading.fault == (sound ? LaneTailFault::None : LaneTailFault::Words));
        CHECK(reading.tail.bodyLength == (sound ? body.size() : 0));
        body += " W";
    }
}

TEST_CASE("the words in front of a tail are not judged", "[addons][lane]") {
    for (const std::string_view thing : {"at by", "no such thing", "~ !", "0 1 2 3 4"}) {
        CAPTURE(thing);
        const std::string body = std::format("spawn {}", thing);
        const LaneTailReading reading = readingOf(body + std::string(kSoundTail));
        CHECK(reading.fault == LaneTailFault::None);
        CHECK(reading.tail.bodyLength == body.size());
    }
}

TEST_CASE("a line is read up to its longest length and no further", "[addons][lane]") {
    CHECK(kLongestLine == 160);
    CHECK(faultOf(LaneTailCorpusFactory::soundLineOf(159)) == LaneTailFault::None);
    CHECK(faultOf(LaneTailCorpusFactory::soundLineOf(160)) == LaneTailFault::None);
    CHECK(faultOf(LaneTailCorpusFactory::soundLineOf(161)) == LaneTailFault::Length);
}

TEST_CASE("a line that is full of short words is refused", "[addons][lane]") {
    std::string line = "spawn";
    while (line.size() + 2 <= kLongestLine) {
        line += " 0";
    }
    CHECK(faultOf(line) == LaneTailFault::Words);
    CHECK(faultOf("spawn ") == LaneTailFault::Words);
    CHECK(faultOf(std::string(kLongestLine, ' ')) == LaneTailFault::Head);
}

TEST_CASE("a finished tail keeps every promise, and each one can be broken alone",
          "[addons][lane]") {
    constexpr usize kLineBytes = 40;
    const LaneTail greatest{.point = {655'360'000, -655'360'000, 655'360'000},
                            .yaw = 3'599'999,
                            .addon = 7,
                            .source = 256,
                            .serial = 65'535,
                            .bodyLength = kLineBytes - 1};
    CHECK(LaneTailBuilder::keepsItsPromises(greatest, kLineBytes));
    CHECK(LaneTailBuilder::keepsItsPromises({.bodyLength = 7}, kLineBytes));
    CHECK_FALSE(LaneTailBuilder::keepsItsPromises({}, kLineBytes));
    for (const BrokenPromise& promise : brokenPromises()) {
        CAPTURE(promise.name);
        LaneTail broken = greatest;
        promise.apply(broken);
        CHECK_FALSE(LaneTailBuilder::keepsItsPromises(broken, kLineBytes));
    }
}

TEST_CASE("a reading that nobody made is no sound one", "[addons][lane]") {
    CHECK(LaneTailReading{}.fault == LaneTailFault::Internal);
}
