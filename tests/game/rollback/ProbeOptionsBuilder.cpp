#include "game/rollback/ProbeOptionsBuilder.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <stdexcept>

#include "game/rollback/InputJournal.h"

namespace gdl::test {
using namespace game;

namespace {
void require(bool condition, std::string_view reason) {
    if (!condition) {
        throw std::runtime_error(std::string(reason));
    }
}

u32 number(std::string_view value) {
    u32 result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    require(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size(),
            "Expected an unsigned integer");
    return result;
}

}

std::optional<LevelRef> ProbeOptionsBuilder::stage(const LevelCatalog& catalog,
                                                   std::string_view name) {
    const bool tower =
        std::ranges::equal(name, std::string_view{"tower"},
                           [](unsigned char a, char b) { return std::tolower(a) == b; });
    return tower ? std::optional{LevelRef::tower()} : catalog.byName(name);
}

ProbeOptions ProbeOptionsBuilder::parse(std::span<const std::string_view> args) {
    ProbeOptions result;
    for (usize index = 0; index < args.size(); ++index) {
        const std::string_view key = args[index];
        if (key == "--rows") {
            result.rows = true;
            continue;
        }
        if (key == "--digest-profile") {
            result.digestProfile = true;
            continue;
        }
        require(index + 1 < args.size(), "Missing option value");
        const std::string_view value = args[++index];
        if (key == "--record") {
            result.record = value;
        } else if (key == "--follow") {
            result.follow = value;
        } else if (key == "--figures") {
            result.figures = value;
        } else if (key == "--before") {
            auto chain = value;
            while (true) {
                const auto separator = chain.find(',');
                require(separator != 0 && !chain.empty() && result.before.size() < 32,
                        "Invalid stage chain");
                result.before.emplace_back(chain.substr(0, separator));
                if (separator == std::string_view::npos) {
                    break;
                }
                chain.remove_prefix(separator + 1);
            }
        } else if (key == "--before-ticks") {
            result.beforeTicks = number(value);
        } else if (key == "--health") {
            result.health = number(value);
        } else if (key == "--aim") {
            require(value == "keys" || value == "mouse", "Aim must be keys or mouse");
            result.aim = value;
        } else if (key == "--verify-every") {
            result.verifyEvery = number(value);
        } else if (key == "--adopt-ticks") {
            result.adoptTicks = number(value);
        } else if (key == "--window") {
            result.window = number(value);
        } else if (key == "--fov-offset") {
            const auto parsed =
                std::from_chars(value.data(), value.data() + value.size(), result.fovOffset);
            require(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() &&
                        result.fovOffset >= -20 && result.fovOffset <= 40,
                    "Invalid FOV offset");
        } else if (key == "--report") {
            result.report = value;
        } else if (key == "--timings") {
            result.timings = value;
        } else if (key == "--timing-warmup") {
            result.timingWarmup = number(value);
        } else if (key == "--enemy-roundtrip") {
            require(value == "0" || value == "1", "Enemy roundtrip must be 0 or 1");
            result.enemyRoundtrip = value == "1";
        } else if (key == "--assets") {
            result.assets = value;
        } else if (key == "--data") {
            result.data = value;
        } else if (key == "--stage") {
            result.stage = value;
        } else if (key == "--workload") {
            require(value == "idle" || value == "combat", "Workload must be idle or combat");
            result.workload = value;
        } else if (key == "--ticks") {
            result.ticks = number(value);
        } else if (key == "--players") {
            result.players = number(value);
        } else if (key == "--render-every") {
            result.renderEvery = number(value);
        } else if (key == "--perturb-tick") {
            result.perturbTick = number(value);
        } else if (key == "--network-role") {
            require(value == "host" || value == "guest", "Network role must be host or guest");
            result.networkRole = value;
        } else if (key == "--ticket") {
            result.ticket = value;
        } else if (key == "--network-path") {
            require(value == "local" || value == "relay", "Network path must be local or relay");
            result.networkPath = value;
        } else if (key == "--network-peer") {
            result.networkPeer = number(value);
        } else if (key == "--input-delay") {
            result.inputDelay = number(value);
        } else if (key == "--input-latency-ms") {
            result.impairment.latencyMs = number(value);
        } else if (key == "--input-jitter-ms") {
            result.impairment.jitterMs = number(value);
        } else if (key == "--input-loss-ppm") {
            result.impairment.lossPpm = number(value);
        } else if (key == "--input-reorder-ppm") {
            result.impairment.reorderPpm = number(value);
        } else if (key == "--input-reorder-ms") {
            result.impairment.reorderMs = number(value);
        } else if (key == "--input-impairment-seed") {
            result.impairment.seed = number(value);
        } else if (key == "--input-outage-tick") {
            result.impairment.outageTick = number(value);
        } else if (key == "--input-outage-ms") {
            result.impairment.outageMs = number(value);
        } else if (key == "--input-outage-peer") {
            result.impairment.outagePeer = number(value);
        } else if (key == "--mechanic") {
            result.mechanics.emplace_back(value);
        } else {
            throw std::runtime_error("Unknown option: " + std::string(key));
        }
    }
    const bool stages = !result.record.empty() || !result.follow.empty();
    require(result.record.empty() || result.follow.empty(), "Choose one of --record and --follow");
    require(result.figures.empty() ||
                (!stages && result.report.empty() && !std::filesystem::exists(result.figures)),
            "Choose a new figures path and no other mode");
    require((!stages && result.figures.empty()) ||
                (result.networkRole.empty() && result.timings.empty()),
            "Conflicting probe modes");
    require(!result.rows || stages, "Rows require --record or --follow");
    require(result.before.empty() || !result.record.empty(), "--before requires --record");
    require(result.beforeTicks != 0 && result.beforeTicks <= EpochInputJournal::kMaxFrames,
            "Invalid warmup ticks");
    require(result.verifyEvery != 0 && result.verifyEvery <= EpochInputJournal::kMaxFrames &&
                result.adoptTicks <= EpochInputJournal::kMaxFrames && result.window != 0 &&
                result.window <= EpochInputJournal::kMaxFrames,
            "Invalid replay interval");
    require(result.health > 0 && result.health <= 1'000'000, "Invalid initial health");
    require(stages || !result.report.empty() || !result.figures.empty(), "--report is required");
    require(result.follow.empty() || std::filesystem::is_directory(result.follow),
            "No recorded stage directory");
    require(!result.enemyRoundtrip || (!result.timings.empty() && result.networkRole.empty()),
            "Enemy roundtrip requires --timings and offline mode");
    require(!std::filesystem::exists(result.report), "Report exists; choose a new path");
    require(result.ticks > 0 && result.ticks <= (stages ? EpochInputJournal::kMaxFrames : 36'000),
            "Ticks exceed probe mode limit");
    require(!result.timings.empty() || result.timingWarmup == 0,
            "Timing warmup requires --timings");
    require(result.timingWarmup < result.ticks, "Timing warmup must leave measured ticks");
    if (!result.timings.empty()) {
        require(!std::filesystem::exists(result.timings), "Timings exist; choose a new path");
        require(std::filesystem::weakly_canonical(result.timings) !=
                    std::filesystem::weakly_canonical(result.report),
                "Timing and observation reports must be distinct");
    }
    require(result.players >= 1 && result.players <= 4, "Players must be 1..4");
    require(result.renderEvery <= 60, "Render interval must be 0..60 ticks");
    require(result.perturbTick <= result.ticks, "Perturbation is outside the run");
    require(result.inputDelay <= RollbackInputs::kMaxDelay, "Input delay must be 0..4");
    require(result.networkRole.empty() || result.timings.empty(),
            "Network rollback reports contain their own native timing metrics");
    require(result.networkRole.empty() == result.ticket.empty(), "Network role requires a ticket");
    require(!result.networkRole.empty() || result.networkPath == "local",
            "Relay path requires network mode");
    require(!result.networkRole.empty() || result.inputDelay == 0, "Delay requires network mode");
    require(result.networkRole.empty() || result.players >= 2,
            "Network probe requires two to four players");
    const auto& impairment = result.impairment;
    require(impairment.latencyMs <= 500 && impairment.jitterMs <= 500 &&
                impairment.lossPpm <= 250'000 && impairment.reorderPpm <= 1'000'000 &&
                impairment.reorderMs <= 500 && impairment.seed != 0 &&
                ((impairment.reorderPpm == 0) == (impairment.reorderMs == 0)),
            "Invalid bounded native input impairment");
    require(
        (impairment.outageMs == 0 && impairment.outageTick == 0 && impairment.outagePeer == 0) ||
            (impairment.outageMs <= 5000 && impairment.outageMs != 0 &&
             impairment.outageTick != 0 && impairment.outageTick < result.ticks &&
             result.ticks - impairment.outageTick > 8 && impairment.outagePeer >= 1 &&
             impairment.outagePeer <= result.players),
        "Outage requires a peer, duration1..5000ms and a tick leaving eight recovery ticks");
    require(!result.networkRole.empty() || !impairment.enabled(),
            "Input impairment requires real network mode");
    if (!result.networkRole.empty()) {
        if (result.networkPeer == 0) {
            result.networkPeer = result.networkRole == "host" ? 1 : 2;
        }
        require(
            result.networkPeer <= result.players &&
                (result.networkRole == "host" ? result.networkPeer == 1 : result.networkPeer >= 2),
            "Network peer does not match its role or player count");
    } else {
        require(result.networkPeer == 0, "Network peer requires network mode");
    }
    return result;
}

std::string_view ProbeOptionsBuilder::usage() {
    return "nativeprobe --record directory [--before tower,G1 --before-ticks 360] [--rows] "
           "[--report rows.jsonl] "
           "[--stage G1 --ticks 1..648000 --players 1..4 --health N --aim keys|mouse --workload "
           "idle|combat]\n"
           "nativeprobe --follow directory [--rows] [--report rows.jsonl] [--verify-every N "
           "--window N --adopt-ticks N --digest-profile --fov-offset degrees --render-every "
           "ticks]\n"
           "nativeprobe --figures figures.json [--assets path]\n"
           "nativeprobe --report path.jsonl [--stage G1|tower|...] [--ticks 600] "
           "[--players 1..4] [--render-every 0..60] [--workload idle|combat] "
           "[--assets path] [--data path] [--perturb-tick tick] [--mechanic id]... "
           "[--timings timings.json --timing-warmup ticks] "
           "[--enemy-roundtrip 0|1 (offline, with timings)] "
           "[--network-role host|guest --network-peer 1..4 --ticket path "
           "--input-delay 0..4 --network-path local|relay]\n"
           "[--input-latency-ms 0..500 --input-jitter-ms 0..500 "
           "--input-loss-ppm 0..250000 --input-reorder-ppm 0..1000000 "
           "--input-reorder-ms 0..500 --input-impairment-seed positive]\n"
           "[--input-outage-tick tick --input-outage-ms 1..5000 --input-outage-peer 1..4]\n"
           "Relay is opt-in public Iroh with direct paths disabled. "
           "Impairment is simulated outbound application input, "
           "not Internet latency. Reliable controls and provider RTT are unmodified.\n"
           "No desktop control, audio device, or persisted saves. "
           "Partial state observation; not a full determinism certificate.\n";
}
}
