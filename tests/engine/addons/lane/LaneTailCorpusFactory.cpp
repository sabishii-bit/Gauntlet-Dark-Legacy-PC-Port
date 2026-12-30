#include "engine/addons/lane/LaneTailCorpusFactory.h"

#include <array>
#include <format>

namespace gdl::test {

namespace {

using Fault = LaneTailFault;

constexpr std::array<u8, 5> kForeignBytes{0x09, 0x00, 0x1F, 0x7F, 0x80};

struct LineWords {
    std::string body = "spawn enemy GRUNT 1 6";
    std::string x = "125000";
    std::string y = "0";
    std::string z = "-400000";
    std::string yaw = "900000";
    std::string addon = "0";
    std::string source = "3";
    std::string serial = "0";

    std::string line() const {
        return std::format("{} at {} {} {} {} by {} {} {}", body, x, y, z, yaw, addon, source,
                           serial);
    }
};

struct FaultyWord {
    std::string word;
    Fault fault = Fault::Spelling;
};

void appendFaultyWords(std::vector<MalformedLaneTail>& corpus, std::string_view place,
                       std::string LineWords::*number, const std::vector<FaultyWord>& words) {
    for (const FaultyWord& faulty : words) {
        LineWords line;
        line.*number = faulty.word;
        corpus.push_back({.name = std::format("{} {}", place, faulty.word),
                          .line = line.line(),
                          .fault = faulty.fault});
    }
}

std::vector<MalformedLaneTail> shapes() {
    return {
        {.name = "empty", .line = "", .fault = Fault::Length},
        {.name = "spawn alone", .line = "spawn", .fault = Fault::Head},
        {.name = "begins at the place",
         .line = "at 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Head},
        {.name = "no thing",
         .line = "spawn at 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "one number less",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 3",
         .fault = Fault::Words},
        {.name = "one number more",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 3 0 0",
         .fault = Fault::Words},
        {.name = "AT",
         .line = "spawn enemy GRUNT 1 6 AT 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "At",
         .line = "spawn enemy GRUNT 1 6 At 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "BY",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 BY 0 3 0",
         .fault = Fault::Words},
        {.name = "a number for at",
         .line = "spawn enemy GRUNT 1 6 5 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "a number for by",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 5 0 3 0",
         .fault = Fault::Words},
        {.name = "at and by exchanged",
         .line = "spawn enemy GRUNT 1 6 by 125000 0 -400000 900000 at 0 3 0",
         .fault = Fault::Words},
        {.name = "at without a space",
         .line = "spawn enemy GRUNT 1 6 at125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "two tails",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 3 0 "
                 "at 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "give",
         .line = "give enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Head},
        {.name = "Spawn",
         .line = "Spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Head},
    };
}

std::vector<MalformedLaneTail> spacesAndBytes() {
    const std::string plain(LaneTailCorpusFactory::kPlainLine);
    std::vector<MalformedLaneTail> corpus{
        {.name = "space in front", .line = " " + plain, .fault = Fault::Head},
        {.name = "space at the end", .line = plain + " ", .fault = Fault::Words},
        {.name = "two spaces before at",
         .line = "spawn enemy GRUNT 1 6  at 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "two spaces between numbers",
         .line = "spawn enemy GRUNT 1 6 at 125000 0  -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "two spaces in the thing",
         .line = "spawn enemy  GRUNT 1 6 at 125000 0 -400000 900000 by 0 3 0",
         .fault = Fault::Words},
        {.name = "line feed at the end", .line = plain + "\n", .fault = Fault::Words},
    };
    for (const u8 byte : kForeignBytes) {
        LineWords line;
        line.body = std::format("spawn enemy GR{}NT 1 6", static_cast<char>(byte));
        corpus.push_back({.name = std::format("byte {:#04x}", byte),
                          .line = line.line(),
                          .fault = Fault::Words});
    }
    return corpus;
}

std::vector<MalformedLaneTail> numbers() {
    std::vector<MalformedLaneTail> corpus;
    appendFaultyWords(corpus, "x", &LineWords::x,
                      {{.word = "00"},
                       {.word = "01"},
                       {.word = "-0"},
                       {.word = "-01"},
                       {.word = "+1"},
                       {.word = "1.0"},
                       {.word = "1e3"},
                       {.word = "0x10"},
                       {.word = "-"},
                       {.word = "--1"},
                       {.word = "inf"},
                       {.word = "nan"},
                       {.word = "1,0"},
                       {.word = "A"},
                       {.word = "655360001", .fault = Fault::Bounds},
                       {.word = "-655360001", .fault = Fault::Bounds},
                       {.word = "999999999", .fault = Fault::Bounds},
                       {.word = "1000000000"},
                       {.word = "4294967296"},
                       {.word = "18446744073709551616"},
                       {.word = std::string(100, '9')}});
    appendFaultyWords(corpus, "y", &LineWords::y,
                      {{.word = "01"}, {.word = "655360001", .fault = Fault::Bounds}});
    appendFaultyWords(corpus, "z", &LineWords::z,
                      {{.word = "01"}, {.word = "655360001", .fault = Fault::Bounds}});
    appendFaultyWords(corpus, "yaw", &LineWords::yaw,
                      {{.word = "3600000", .fault = Fault::Bounds},
                       {.word = "-1"},
                       {.word = "-0"},
                       {.word = "09"},
                       {.word = "10000000"},
                       {.word = "90.0"}});
    appendFaultyWords(corpus, "addon", &LineWords::addon,
                      {{.word = "8", .fault = Fault::Bounds},
                       {.word = "10"},
                       {.word = "00"},
                       {.word = "-1"},
                       {.word = "a"}});
    appendFaultyWords(corpus, "source", &LineWords::source,
                      {{.word = "257", .fault = Fault::Bounds},
                       {.word = "1000"},
                       {.word = "00"},
                       {.word = "-1"},
                       {.word = "256a"}});
    appendFaultyWords(corpus, "serial", &LineWords::serial,
                      {{.word = "65536", .fault = Fault::Bounds},
                       {.word = "100000"},
                       {.word = "01"},
                       {.word = "-1"},
                       {.word = "4294967296"}});
    return corpus;
}

std::vector<MalformedLaneTail> lengths() {
    return {{.name = "one byte too long",
             .line = LaneTailCorpusFactory::soundLineOf(161),
             .fault = Fault::Length},
            {.name = "far too long",
             .line = LaneTailCorpusFactory::soundLineOf(4'096),
             .fault = Fault::Length}};
}

} // namespace

std::vector<MalformedLaneTail> LaneTailCorpusFactory::malformed() {
    std::vector<MalformedLaneTail> corpus = shapes();
    for (const std::vector<MalformedLaneTail>& group : {spacesAndBytes(), numbers(), lengths()}) {
        corpus.insert(corpus.end(), group.begin(), group.end());
    }
    return corpus;
}

std::vector<SoundLaneTail> LaneTailCorpusFactory::sound() {
    const LaneTail plain{.point = {125'000, 0, -400'000},
                         .yaw = 900'000,
                         .addon = 0,
                         .source = 3,
                         .serial = 0,
                         .bodyLength = 21};
    const auto changed = [&plain](const auto& change) {
        LaneTail tail = plain;
        change(tail);
        return tail;
    };
    return {
        {.name = "the plain line", .line = std::string(kPlainLine), .tail = plain},
        {.name = "all numbers 0",
         .line = "spawn enemy GRUNT 1 6 at 0 0 0 0 by 0 0 0",
         .tail = {.bodyLength = 21}},
        {.name = "the greatest x",
         .line = "spawn enemy GRUNT 1 6 at 655360000 0 -400000 900000 by 0 3 0",
         .tail = changed([](LaneTail& tail) { tail.point[0] = 655'360'000; })},
        {.name = "the least x",
         .line = "spawn enemy GRUNT 1 6 at -655360000 0 -400000 900000 by 0 3 0",
         .tail = changed([](LaneTail& tail) { tail.point[0] = -655'360'000; })},
        {.name = "the longest line that is formed",
         .line = longestFormedLine(),
         .tail = {.point = {-655'360'000, -655'360'000, -655'360'000},
                  .yaw = 3'599'999,
                  .addon = 7,
                  .source = 256,
                  .serial = 65'535,
                  .bodyLength = 62}},
        {.name = "the greatest yaw",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 3599999 by 0 3 0",
         .tail = changed([](LaneTail& tail) { tail.yaw = 3'599'999; })},
        {.name = "the last add-on",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 7 3 0",
         .tail = changed([](LaneTail& tail) { tail.addon = 7; })},
        {.name = "the last entry",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 255 0",
         .tail = changed([](LaneTail& tail) { tail.source = 255; })},
        {.name = "the source after the last entry",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 256 0",
         .tail = changed([](LaneTail& tail) { tail.source = 256; })},
        {.name = "the last serial",
         .line = "spawn enemy GRUNT 1 6 at 125000 0 -400000 900000 by 0 3 65535",
         .tail = changed([](LaneTail& tail) { tail.serial = 65'535; })},
        {.name = "a thing of two words",
         .line = "spawn item LANTERN at 125000 0 -400000 900000 by 0 3 0",
         .tail = changed([](LaneTail& tail) { tail.bodyLength = 18; })},
        {.name = "an item named AT",
         .line = "spawn item AT at 125000 0 -400000 900000 by 0 3 0",
         .tail = changed([](LaneTail& tail) { tail.bodyLength = 13; })},
        {.name = "an object named BY from the map AT",
         .line = "spawn object BY AT at 125000 0 -400000 900000 by 0 3 0",
         .tail = changed([](LaneTail& tail) { tail.bodyLength = 18; })},
        {.name = "the longest line that may be read",
         .line = soundLineOf(kLongestLine),
         .tail = changed([](LaneTail& tail) { tail.bodyLength = 124; })},
    };
}

std::string LaneTailCorpusFactory::longestFormedLine() {
    return LineWords{
        .body = std::format("spawn object {} {}", std::string(32, 'O'), std::string(16, 'M')),
        .x = "-655360000",
        .y = "-655360000",
        .z = "-655360000",
        .yaw = "3599999",
        .addon = "7",
        .source = "256",
        .serial = "65535"}
        .line();
}

std::string LaneTailCorpusFactory::soundLineOf(usize length) {
    LineWords line{.body = "spawn item "};
    const usize shorter = line.line().size();
    line.body += std::string(length - shorter, 'L');
    return line.line();
}

std::vector<u8> LaneTailCorpusFactory::bytesOf(std::string_view line) {
    return {line.begin(), line.end()};
}

} // namespace gdl::test
