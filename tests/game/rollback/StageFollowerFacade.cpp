#include "game/rollback/StageFollowerFacade.h"

#include <algorithm>
#include <array>
#include <map>
#include <numeric>

#include "engine/io/ByteReader.h"

#include "game/context/GameServices.h"
#include "game/rollback/ProbeOptionsBuilder.h"
#include "game/rollback/StageOpeningJsonAdapter.h"
#include "game/rollback/StageProbeState.h"

namespace gdl::test {
using namespace game;
using namespace stage_probe;

namespace {
using Status = Driver::Status;
using Periods = std::map<u64, std::string>;

EpochInputJournal journalFrom(const MatchContext& context, std::span<const u8> bytes, u64 ticks) {
    EpochInputJournal journal;
    ensure(journal.open(context.epoch, context.owners), "Invalid journal owners");
    ByteReader reader(bytes);
    const u8 seats = MatchContext::seatsOf(context.owners).bits();
    while (!reader.atEnd()) {
        const auto length = reader.readU32();
        auto chunk = JournalPacket::decode(reader.readBytes(length));
        ensure(chunk && chunk->epoch == context.epoch && chunk->seats == seats &&
                   chunk->firstTick == journal.through() + 1 && chunk->last == reader.atEnd() &&
                   journal.through() + chunk->count <= ticks,
               "Missing or out-of-order journal chunk");
        for (u16 index = 0; index < chunk->count; ++index) {
            JournalFrame frame{};
            usize offset = index;
            for (usize seat = 0; seat < frame.size(); ++seat) {
                if (context.owners[seat] != 0) {
                    frame[seat] = std::move(chunk->commands[offset]);
                    offset += chunk->count;
                }
            }
            ensure(journal.append(chunk->firstTick + index, frame), "Invalid journal command");
        }
    }
    ensure(journal.through() == ticks, "Incomplete journal stream");
    return journal;
}

Periods readPeriods(const std::filesystem::path& path, const Json& record, u64 ticks) {
    ensure(record.at("digests_sha256").get<std::string>() == checksum(readFile(path)),
           "Recorded digest log changed");
    std::ifstream stream(path);
    Periods periods;
    u64 next = std::min(ticks, Driver::kDigestPeriod);
    for (std::string line; std::getline(stream, line);) {
        const Json row = Json::parse(line);
        const auto tick = row.at("tick").get<u64>();
        const auto digest = row.at("digest").get<std::string>();
        ensure(tick == next && digest.size() == Digest{}.size() * 2 &&
                   periods.emplace(tick, digest).second,
               "Invalid period record");
        next = std::min(ticks, next + Driver::kDigestPeriod);
    }
    ensure(stream.eof() && periods.contains(ticks), "Missing last period");
    return periods;
}

struct ReplayMeasurements {
    std::vector<f64> advances;
    std::vector<f64> live;
    std::vector<f64> saved;
    std::map<std::string, f64> owners;
    f64 adopt = 0;
    usize differentLive = 0;
    usize differentSaved = 0;
};

void advanceJournal(Driver& driver, const EpochInputJournal& journal, u32 adoptTicks,
                    const std::function<void(u64)>& observe, Status expectedLast,
                    ReplayMeasurements& measurements) {
    const auto through = journal.through();
    ensure(through != 0 && driver.nextTick() == 1,
           "Follower needs an opening and a non-empty journal");
    const auto window = adoptTicks == 0 ? through : adoptTicks;
    measurements.advances.reserve(static_cast<usize>(through));
    for (u64 from = 1; from <= through; from += window) {
        const u64 end = std::min(through, from + window - 1);
        const auto start = Clock::now();
        for (u64 tick = from; tick <= end; ++tick) {
            const auto frame = *journal.frame(tick);
            std::array<InputCommand, InputCommand::kSeats> commands;
            usize count = 0;
            for (usize seat = 0; seat < frame.size(); ++seat) {
                if (journal.owners()[seat] != 0) {
                    commands[count++] = frame[seat];
                }
            }
            ensure(driver.adopt(std::span(commands).first(count)),
                   "Native driver refused recorded inputs");
        }
        if (from == 1) {
            ensure(driver.beginRebuild(through), "Follower could not begin rebuilding");
        }
        measurements.adopt += elapsed(start);
        for (u64 tick = from; tick <= end; ++tick) {
            const auto before = Clock::now();
            const auto result = driver.advance(true);
            measurements.advances.push_back(elapsed(before));
            ensure(result.status == (tick == through ? expectedLast : Status::Advanced) &&
                       driver.confirmedTick() == tick && result.frames.size() == 1 &&
                       result.frames.front().audio,
                   std::format("Unexpected replay at tick {} status {} failure {}", tick,
                               static_cast<u32>(result.status),
                               static_cast<u32>(driver.failure())));
            if (observe) {
                observe(tick);
            }
        }
    }
    ensure(driver.finishRebuild(), "Follower could not resume native sampling");
}

void verify(StageProbeState& state, PlayScene::LocalSnapshot& snapshot, const Periods& periods,
            const ProbeOptions& options, StageRowObserver& rows, ReplayMeasurements& measured,
            u64 tick, u64 ticks) {
    const bool verifyPeriod =
        tick == ticks || tick % (Driver::kDigestPeriod * options.verifyEvery) == 0;
    if (!verifyPeriod && !options.rows) {
        return;
    }
    Profile profile;
    const auto started = Clock::now();
    const auto live = state.live(options.rows || options.digestProfile ? &profile : nullptr);
    if (verifyPeriod) {
        measured.live.push_back(elapsed(started));
        const auto saving = Clock::now();
        const auto saved = state.saved(snapshot);
        measured.saved.push_back(elapsed(saving));
        const auto& expected = periods.at(tick);
        measured.differentLive += hexDigest(live) != expected ? 1 : 0;
        measured.differentSaved += hexDigest(saved) != expected ? 1 : 0;
        if (options.digestProfile) {
            for (const auto& sample : profile.samples) {
                measured.owners[std::string(sample.owner)] += sample.microseconds;
            }
        }
    }
    if (options.rows) {
        rows.write(tick, profile, live, state.driver.journal());
    }
}

f64 total(std::span<const f64> samples) {
    return std::accumulate(samples.begin(), samples.end(), 0.0);
}

Json reportOf(const Json& record, const ProbeOptions& options, const ReplayMeasurements& timings,
              f64 load, f64 decode) {
    const f64 duration = total(timings.advances);
    const f64 overall =
        decode + timings.adopt + duration + total(timings.live) + total(timings.saved);
    ensure(duration > 0, "Missing replay timing");
    const auto ticks = timings.advances.size();
    Json report = record;
    report["host_load_ms"] = record.at("load_ms");
    report["load_ms"] = load;
    report["adopt_ticks"] = options.adoptTicks;
    report["verify_every"] = options.verifyEvery;
    report["window"] = options.window;
    report["decode_ms"] = decode;
    report["adopt_ms"] = timings.adopt;
    report["replay"] = {
        {"ticks", ticks},
        {"wall_ms", duration},
        {"rate_ticks_per_s", 1000.0 * static_cast<f64>(ticks) / duration},
        {"rate_total", 1000.0 * static_cast<f64>(ticks) / overall},
        {"per_tick", summary(timings.advances)},
        {"ticks_over_8ms",
         std::ranges::count_if(timings.advances, [](f64 time) { return time > 8; })},
        {"windows", summarizeWindows(timings.advances, options.window)}};
    report["verify"] = {
        {"periods_checked", timings.live.size()},     {"mismatches_live", timings.differentLive},
        {"mismatches_saved", timings.differentSaved}, {"d_live", summary(timings.live)},
        {"d_saved", summary(timings.saved)},          {"owners_total_us", timings.owners}};
    return report;
}
}

void StageFollowerFacade::advance(Driver& driver, const EpochInputJournal& journal,
                                  const std::function<void(u64)>& observe, Status expectedLast) {
    ReplayMeasurements measurements;
    advanceJournal(driver, journal, JournalPacket::kMaxTicks, observe, expectedLast, measurements);
}

void StageFollowerFacade::replay(RenderDevice& device, const GameServices& services,
                                 const Opening& opening, const EpochInputJournal& journal,
                                 const Observer& observe) {
    ensure(services.levels != nullptr && journal.through() > 0, "Missing replay stage or journal");
    auto context = matchFor(*services.levels, opening, journal.epoch());
    ensure(context.owners == journal.owners(), "Replay needs a lone host");
    const auto first = *journal.frame(1);
    for (usize i = 0; i < context.owners.size(); ++i) {
        if (context.owners[i] != 0) {
            context.grants[i] = first[i].grant;
        }
    }
    f32 stopTime = 0;
    StageOpeningBuilder stages;
    stages.bind(device, services, {.stopTimeTotal = &stopTime});
    auto state = std::make_unique<StageProbeState>();
    state->open(stages, opening, context, true);
    advance(state->driver, journal, [&](u64 tick) {
        Profile profile;
        const auto live = state->live(&profile);
        observe(tick, live, profile);
    });
}

Json StageFollowerFacade::follow(RenderDevice& device, const GameServices& services,
                                 const ProbeOptions& options, const Json& identity) {
    const auto& dir = options.follow;
    const auto record = Json::parse(readTextFile(dir / "record.json"));
    ensure(record.at("schema") == 1 && record.at("identity") == identity &&
               services.levels != nullptr && options.verifyEvery > 0 && options.window > 0,
           "Incompatible stage record");
    const auto ticks = record.at("ticks").get<u64>();
    ensure(ticks != 0 && ticks <= EpochInputJournal::kMaxFrames, "Invalid stage duration");
    const auto serialized = readFile(dir / "opening.json");
    ensure(record.at("opening_sha256").get<std::string>() == checksum(serialized),
           "Recorded stage opening changed");
    const std::string text(serialized.begin(), serialized.end());
    const auto opening = StageOpeningJsonAdapter::decode(*services.levels, text);
    const auto context = matchFor(*services.levels, opening, record.at("epoch").get<u64>());
    ensure(record.at("players") == opening.members.size() && context.valid(),
           "Invalid stage context");
    const auto bytes = readFile(dir / "journal.bin");
    ensure(record.at("journal").at("sha256").get<std::string>() == checksum(bytes),
           "Recorded journal changed");
    const auto periods = readPeriods(dir / "digests.jsonl", record, ticks);
    auto last = Status::Advanced;
    if (const auto& terminal = record.at("terminal"); !terminal.is_null()) {
        last = static_cast<Status>(terminal.at("status").get<u32>());
        ensure(terminal.at("tick") == ticks &&
                   (last == Status::Travel || last == Status::GameOver || last == Status::Leave),
               "Invalid recorded stage terminal");
    }
    StageRowObserver rows;
    if (options.rows) {
        rows.open(options.report.empty() ? dir / "follower.jsonl" : options.report, record,
                  options.renderEvery);
    }
    const auto started = Clock::now();
    f32 stopTime = 0;
    StageOpeningBuilder stages;
    stages.bind(device, services, {.stopTimeTotal = &stopTime});
    auto state = std::make_unique<StageProbeState>();
    state->open(stages, opening, context, true);
    const auto load = elapsed(started);
    const auto decoding = Clock::now();
    const auto journal = journalFrom(context, bytes, ticks);
    const auto decode = elapsed(decoding);
    ReplayMeasurements timings;
    PlayScene::LocalSnapshot snapshot;
    advanceJournal(
        state->driver, journal, options.adoptTicks,
        [&](u64 tick) {
            state->render(device, tick, options.renderEvery);
            verify(*state, snapshot, periods, options, rows, timings, tick, ticks);
        },
        last, timings);
    if (options.rows) {
        rows.finish(ticks);
    }
    const auto report = reportOf(record, options, timings, load, decode);
    const auto path = options.report.empty() || options.rows ? dir / "follow.json" : options.report;
    ensure(!std::filesystem::exists(path), "Follower report exists; choose another path");
    writeTextFile(path, report.dump(2));
    ensure(timings.differentLive == 0 && timings.differentSaved == 0,
           "Replay did not match the host; see " + path.string());
    return report;
}
}
