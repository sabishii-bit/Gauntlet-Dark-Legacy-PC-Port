#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/ByteReader.h"
#include "engine/io/File.h"

#include "game/rollback/StageChainProbeBuilder.h"
#include "game/rollback/StageOpeningJsonAdapter.h"
#include "game/rollback/StageProbeFixture.h"

namespace {
using namespace gdl;

TEST_CASE("a native leader records the full opening, real input packets and confirmed hashes",
          "[assets][probe-record]") {
    auto context = std::make_unique<test::StageProbeFixture>("leader-stage");
    const auto& options = context->options;
    const auto& root = options.record;
    auto record = test::StageChainProbeBuilder::record(context->device, context->services, options,
                                                       context->identity);
    REQUIRE(nlohmann::json::parse(readTextFile(root / "record.json")) == record);
    const auto opening =
        test::StageOpeningJsonAdapter::decode(context->levels, readTextFile(root / "opening.json"));
    CHECK(opening.stage.name == "G1");
    REQUIRE(opening.members.size() == 2);
    CHECK(opening.members[0].save.progress().inventory.keys == 9);
    const auto bytes = readFile(root / "journal.bin");
    ByteReader packets(bytes);
    u64 through = 0;
    while (!packets.atEnd()) {
        const auto length = packets.readU32();
        const auto chunk = game::JournalPacket::decode(packets.readBytes(length));
        REQUIRE(chunk);
        CHECK(chunk->seats == 3);
        CHECK(chunk->last == packets.atEnd());
        CHECK(chunk->firstTick == through + 1);
        through += chunk->count;
    }
    CHECK(through == options.ticks);
    CHECK(record.at("journal").at("commands") == options.players * options.ticks);
    const auto digests = readTextFile(root / "digests.jsonl");
    CHECK(std::ranges::count(digests, '\n') == 5);
    CHECK_THROWS(test::StageChainProbeBuilder::record(context->device, context->services, options,
                                                      context->identity));
}

TEST_CASE("a warm tower leader carries the departing party through a real travel command",
          "[assets][probe-record]") {
    auto context = std::make_unique<test::StageProbeFixture>("warm-leader");
    auto& options = context->options;
    options.before = {"tower"};
    options.ticks = 600;
    auto record = test::StageChainProbeBuilder::record(context->device, context->services, options,
                                                       context->identity);
    CHECK(record.at("epoch") == 2);
    CHECK(record.at("host").at("recorded_sounds").get<usize>() > 0);
    const auto opening = test::StageOpeningJsonAdapter::decode(
        context->levels, readTextFile(options.record / "opening.json"));
    CHECK(opening.stage.name == options.stage);
    REQUIRE(opening.members.size() == options.players);
    CHECK(opening.members.back().save.character == 1);
    CHECK(opening.options.arrivalWorld == game::LevelRef::kTowerRealm);
    CHECK_FALSE(opening.options.arriving);
}
}
