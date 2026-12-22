#include "game/rollback/StageChainProbeBuilder.h"

#include <algorithm>
#include <array>
#include <numeric>
#include <optional>
#include <utility>

#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"

#include "game/context/GameServices.h"
#include "game/rollback/ProbeOptionsBuilder.h"
#include "game/rollback/ProbeWorkloadFactory.h"
#include "game/rollback/StageOpeningJsonAdapter.h"
#include "game/rollback/StageProbeState.h"

namespace gdl::test {
using namespace game;
using namespace stage_probe;

namespace {
using Status = Driver::Status;

Opening startingParty(const ProbeOptions& options, const LevelRef& stage) {
    std::vector<PartyMember> members;
    for (u32 seat = 0; seat < options.players; ++seat) {
        CharacterSave save;
        save.name = "PROBE";
        save.character = static_cast<s32>(seat);
        save.color = static_cast<s32>(seat);
        save.progress().health = static_cast<s32>(options.health);
        save.progress().inventory.addKeys(9);
        save.progress().inventory.addPotions(static_cast<s32>(seat + 1), 9);
        members.push_back({static_cast<s32>(seat), save});
    }
    PlayOptions play;
    play.welcome = false;
    return Opening::capture(stage, members, play, {}, 0);
}

Driver::Result step(StageProbeState& state, const SessionInputs::Frame& frame,
                    std::optional<ConsoleAction> command, f64& milliseconds) {
    auto& driver = state.driver;
    const auto tick = driver.nextTick();
    ensure(driver.sample(frame, std::move(command)), "Native leader refused sampled input");
    const auto started = Clock::now();
    auto result = driver.advance(true);
    milliseconds = elapsed(started);
    ensure(result.status != Status::Failed && result.status != Status::Held &&
               driver.confirmedTick() == tick && result.frames.size() == 1 && result.audio &&
               result.frames.front().audio,
           std::format("Native stage did not advance tick {}: failure {}", tick,
                       static_cast<u32>(driver.failure())));
    state.scene.dispatchRecordedAudio(*result.audio);
    state.scene.serviceRecordedAudio(1.0f / 60);
    return result;
}

Opening travel(StageProbeState& state, const LevelRef& next, const ProbeOptions& options,
               const ProbeWorkloadFactory& workload, const f32& stopTime) {
    constexpr u32 kTravelBudget = 600;
    auto& scene = state.scene;
    for (u32 tick = 1; tick <= options.beforeTicks + kTravelBudget; ++tick) {
        std::optional<ConsoleAction> action;
        if (tick == options.beforeTicks && !scene.consoleTravelRequest()) {
            action = ConsoleAction{0, next.isTower() ? "goto tower" : "goto " + next.name};
        }
        f64 duration = 0;
        const auto result = step(state, workload.frame(tick), std::move(action), duration);
        if (result.status == Status::Advanced) {
            continue;
        }
        ensure(result.status == Status::Travel && scene.destination().name == next.name &&
                   !scene.secretTravel(),
               "Warm-up departed for the wrong level");
        auto members = scene.party();
        PlayOptions destination;
        destination.welcome = false;
        destination.arrivalWorld = static_cast<u32>(std::max(0, state.world.ref().realmId));
        if (const auto& request = scene.consoleTravelRequest()) {
            destination.position = request->position;
            destination.yaw = request->yaw;
        } else {
            ensure(state.world.isTower(), "Warm-up through a results shop is unsupported");
            destination.arriving = true;
        }
        std::array<ConsoleCheats, PlayOptions::kSeats> cheats{};
        for (usize index = 0; index < cheats.size(); ++index) {
            cheats[index] = scene.cheats(static_cast<s32>(index));
        }
        return Opening::capture(next, members, destination, cheats, stopTime);
    }
    throw std::runtime_error("Warm-up did not leave its level");
}

Json archiveJournal(const EpochInputJournal& journal, const std::filesystem::path& directory,
                    const StageChainProbeBuilder::Compressor& compressor) {
    const auto started = Clock::now();
    const auto chunks = JournalPacket::chunks(journal, 1, journal.through(), true);
    ensure(!chunks.empty(), "Missing native journal");
    std::vector<u8> bytes;
    ByteWriter writer(bytes);
    usize commands = 0;
    for (const auto& chunk : chunks) {
        const auto packet = JournalPacket::encode(chunk);
        ensure(packet.has_value(), "Journal encoding failed");
        writer.writeU32(static_cast<u32>(packet->size()));
        writer.writeBytes(*packet);
        commands += chunk.commands.size();
    }
    const auto serve = elapsed(started);
    writeFile(directory / "journal.bin", bytes);
    Json measurements{{"commands", commands},
                      {"chunks", chunks.size()},
                      {"bytes_raw", bytes.size()},
                      {"bytes_per_tick_raw",
                       static_cast<f64>(bytes.size()) / static_cast<f64>(journal.through())},
                      {"serve_ms", serve},
                      {"sha256", checksum(bytes)}};
    if (compressor) {
        ByteReader reader(bytes);
        usize compressed = 0;
        while (!reader.atEnd()) {
            const auto length = reader.readU32();
            compressed += sizeof(u32) + compressor(reader.readBytes(length));
        }
        measurements["bytes_lz4_chunks"] = compressed;
        measurements["bytes_lz4_stream"] = compressor(bytes);
        measurements["bytes_per_tick_lz4_chunks"] =
            static_cast<f64>(compressed) / static_cast<f64>(journal.through());
    }
    return measurements;
}

void runLeader(StageProbeState& state, RenderDevice& device, const ProbeOptions& options,
               const ProbeWorkloadFactory& workload, Json& record) {
    std::vector<f64> durations;
    usize sounds = 0;
    usize mostEnemies = 0;
    usize moved = 0;
    StageRowObserver rows;
    if (options.rows) {
        rows.open(options.report.empty() ? options.record / "rows.jsonl" : options.report, record,
                  options.renderEvery);
    }
    std::ofstream log;
    log.exceptions(std::ios::badbit | std::ios::failbit);
    log.open(options.record / "digests.jsonl", std::ios::binary);
    auto& scene = state.scene;
    auto& driver = state.driver;
    for (u32 tick = 1; tick <= options.ticks; ++tick) {
        const auto before = scene.actor(0)->position();
        f64 duration = 0;
        const auto result = step(state, workload.frame(tick), std::nullopt, duration);
        durations.push_back(duration);
        const auto& audio = *result.frames.front().audio;
        sounds += audio.finite.events.size() + audio.loops.size();
        mostEnemies = std::max(mostEnemies, scene.enemies().count());
        moved += before != scene.actor(0)->position() ? 1 : 0;
        state.render(device, tick, options.renderEvery);
        std::optional<Digest> expected;
        if (tick % Driver::kDigestPeriod == 0) {
            ensure(result.digests.size() == 1 && result.digests.front().tick == tick,
                   "Missing leader digest");
            expected = result.digests.front().digest;
        }
        if (result.terminalDigest) {
            expected = result.terminalDigest->digest;
            record["terminal"] = {{"tick", tick}, {"status", static_cast<u32>(result.status)}};
        }
        if (tick == options.ticks && !expected) {
            PlayScene::LocalSnapshot snapshot;
            expected = state.saved(snapshot);
        }
        if (expected) {
            log << Json{{"tick", tick}, {"digest", hexDigest(*expected)}}.dump() << '\n';
        }
        if (options.rows) {
            Profile profile;
            const auto observed = state.live(&profile);
            ensure(!expected || *expected == observed, "Leader live and saved digests disagree");
            rows.write(tick, profile, observed, driver.journal());
        }
        if (result.status != Status::Advanced) {
            break;
        }
    }
    log.close();
    const u64 through = driver.journal().through();
    if (options.rows) {
        rows.finish(through);
    }
    record["ticks"] = through;
    record["host"] = {{"per_tick", summary(durations)},
                      {"recorded_sounds", sounds},
                      {"most_enemies", mostEnemies},
                      {"moved_ticks", moved}};
}
}

Json StageChainProbeBuilder::record(RenderDevice& device, const GameServices& services,
                                    const ProbeOptions& options, const Json& identity,
                                    const Compressor& compressedBytes) {
    ensure(services.levels != nullptr && !options.record.empty() && options.ticks > 0 &&
               options.ticks <= EpochInputJournal::kMaxFrames,
           "Invalid stage record parameters");
    const auto& catalog = *services.levels;
    std::vector<LevelRef> chain;
    for (const auto& name : options.before) {
        const auto level = ProbeOptionsBuilder::stage(catalog, name);
        ensure(level.has_value(), "Unknown warm-up level " + name);
        chain.push_back(*level);
    }
    const auto stage = ProbeOptionsBuilder::stage(catalog, options.stage);
    ensure(stage.has_value(), "Unknown stage " + options.stage);
    chain.push_back(*stage);
    ensure(std::filesystem::create_directories(options.record) ||
               std::filesystem::is_empty(options.record),
           "Choose an empty stage record directory");
    const ProbeWorkloadFactory workload(options);
    auto opening = startingParty(options, chain.front());
    f32 stopTime = 0;
    StageOpeningBuilder stages;
    stages.bind(device, services, {.stopTimeTotal = &stopTime});
    for (usize index = 1; index < chain.size(); ++index) {
        const auto context = matchFor(catalog, opening, index);
        auto warm = std::make_unique<StageProbeState>();
        warm->open(stages, opening, context, false);
        opening = travel(*warm, chain[index], options, workload, stopTime);
    }
    const auto context = matchFor(catalog, opening, chain.size());
    const auto text = StageOpeningJsonAdapter::encode(catalog, opening);
    writeTextFile(options.record / "opening.json", text);
    Json record{{"schema", 1},
                {"stage", options.stage},
                {"before", options.before},
                {"before_ticks", options.beforeTicks},
                {"players", options.players},
                {"workload", options.workload},
                {"aim", options.aim},
                {"ticks", options.ticks},
                {"epoch", context.epoch},
                {"identity", identity},
                {"terminal", nullptr},
                {"opening_sha256", checksum(readFile(options.record / "opening.json"))}};
    auto state = std::make_unique<StageProbeState>();
    const auto started = Clock::now();
    state->open(stages, opening, context, false);
    record["load_ms"] = elapsed(started);
    runLeader(*state, device, options, workload, record);
    record["journal"] = archiveJournal(state->driver.journal(), options.record, compressedBytes);
    record["digests_sha256"] = checksum(readFile(options.record / "digests.jsonl"));
    writeTextFile(options.record / "record.json", record.dump(2));
    if (!options.rows && !options.report.empty() &&
        options.report != options.record / "record.json") {
        ensure(!std::filesystem::exists(options.report), "Output file exists");
        writeTextFile(options.report, record.dump(2));
    }
    return record;
}
}
