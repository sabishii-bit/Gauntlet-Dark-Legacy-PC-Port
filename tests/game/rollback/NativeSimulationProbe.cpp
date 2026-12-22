#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <lz4.h>
#include <nlohmann/json.hpp>

#include "engine/assets/StringTable.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/io/Sha256.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "game/app/NativeOnlineIdentity.h"
#include "game/characters/CharacterProfile.h"
#include "game/mechanics/MechanicCatalog.h"
#include "game/netplay/AssetDigest.h"
#include "game/rollback/InputCommand.h"
#include "game/rollback/LoadTimingCommand.h"
#include "game/rollback/NativeProbeLink.h"
#include "game/rollback/NativeProbeTiming.h"
#include "game/rollback/ProbeOptionsBuilder.h"
#include "game/rollback/ProbeWorkloadFactory.h"
#include "game/rollback/SessionInputs.h"
#include "game/rollback/StageChainProbeBuilder.h"
#include "game/rollback/StageFollowerFacade.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCombatFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;

void require(bool condition, std::string_view reason) {
    if (!condition) {
        throw std::runtime_error(std::string(reason));
    }
}

std::string hex(std::span<const u8> bytes) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const u8 byte : bytes) {
        result += kDigits[byte >> 4U];
        result += kDigits[byte & 15U];
    }
    return result;
}

std::string digest(std::span<const u8> bytes) {
    Sha256 hash;
    hash.update(bytes);
    return hash.hex();
}

std::string eventDigest(const PlayScene::OutputLedger::Journal& journal) {
    NativeStateDigest digest;
    digest.string("native-probe/output/1");
    digest.wide(journal.events.size());
    for (const auto& event : journal.events) {
        const auto& [id, policy, payload, loop] = event;
        digest.values(id, policy, loop, payload.index());
        std::visit(
            [&](const auto& value) {
                using Value = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<Value, PlayScene::RumbleOutput>) {
                    digest.fields<3>(value);
                } else if constexpr (std::is_same_v<Value, PlayScene::ShopReceiptOutput>) {
                    digest.values(value.seat, value.leaves);
                    const auto profile = CharacterProfilePacket::encode(value.profile);
                    digest.flag(profile.has_value());
                    if (profile) {
                        digest.bytes(*profile);
                    }
                } else if constexpr (std::is_same_v<Value, play_records::ImportedSoundCommand>) {
                    value.describe(digest);
                } else {
                    digest.fields<1>(value);
                }
            },
            payload);
    }
    return hex(digest.finish());
}

std::string audioDigest(const SceneSoundEvents::Frame& frame) {
    NativeStateDigest digest;
    digest.string("native-probe/audio/1");
    const auto payload = [&](const SceneSoundPayload& value) {
        const auto& [resource, volume, pan, after, playback, start] = value;
        digest.fields<2>(resource);
        digest.values(volume, pan, after, playback, start);
    };
    const auto& [finite, loops] = frame;
    const auto& [events] = finite;
    digest.wide(events.size());
    for (const auto& event : events) {
        const auto& [id, policy, sound, loop] = event;
        digest.values(id, policy, loop);
        payload(sound);
    }
    digest.wide(loops.size());
    for (const auto& loop : loops) {
        const auto& [key, sound] = loop;
        digest.value(key);
        payload(sound);
    }
    return hex(digest.finish());
}

Json impairmentConfig(const test::NativeProbeImpairment& value) {
    return {{"mode", value.enabled() ? "simulated-application-input" : "none"},
            {"scope", "outbound-unreliable-input-only"},
            {"reliable_impaired", false},
            {"latency_ms", value.latencyMs},
            {"jitter_ms", value.jitterMs},
            {"loss_ppm", value.lossPpm},
            {"reorder_ppm", value.reorderPpm},
            {"reorder_ms", value.reorderMs},
            {"seed", value.seed},
            {"outage_tick", value.outageTick},
            {"outage_ms", value.outageMs},
            {"outage_peer", value.outagePeer}};
}
Json networkMetrics(const test::NativeProbeLink::Metrics& value) {
    const auto& injected = value.impairment;
    Json paths = Json::array();
    for (const auto& link : value.links) {
        paths.push_back({{"peer", link.peer},
                         {"samples", link.samples},
                         {"relay_samples", link.relaySamples},
                         {"direct_samples", link.directSamples},
                         {"unavailable_samples", link.unavailableSamples},
                         {"rtt_p50_ms", link.rttP50Ms},
                         {"rtt_p95_ms", link.rttP95Ms},
                         {"rtt_max_ms", link.rttMaxMs}});
    }
    return {{"sampled_inputs", value.sampledInputs},
            {"input_sample_to_first_native_update_p50_ms", value.inputToUpdateP50Ms},
            {"input_sample_to_first_native_update_p95_ms", value.inputToUpdateP95Ms},
            {"native_ticks", value.simulation.nativeTicks},
            {"replay_ticks", value.simulation.replayTicks},
            {"corrections", value.simulation.corrections},
            {"max_replay", value.simulation.maxReplay},
            {"stalls", value.simulation.stalls},
            {"pacing_idles", value.simulation.pacingIdles},
            {"prediction_max_ticks", value.predictionMaxTicks},
            {"correction_p50_ms", value.correctionP50Ms},
            {"correction_p95_ms", value.correctionP95Ms},
            {"correction_max_ms", value.correctionMaxMs},
            {"link_rtt_ms", value.linkRttMs},
            {"transport", {{"local_peer", value.localPeer}, {"links", paths}}},
            {"impairment",
             {{"attempted", injected.attempted},
              {"enqueued", injected.enqueued},
              {"transmitted", injected.transmitted},
              {"loss_dropped", injected.lossDropped},
              {"outage_dropped", injected.outageDropped},
              {"reordered", injected.reordered},
              {"oldest_recovery_datagrams", injected.oldestRecoveryDatagrams},
              {"queue_peak", injected.queuePeak},
              {"queue_pending", injected.queuePending},
              {"queue_abandoned", injected.queueAbandoned},
              {"outage_started_tick", injected.outageStartedTick},
              {"outage_finished", injected.outageFinished},
              {"outage_elapsed_ms", injected.outageElapsedMs},
              {"outage_progress",
               {{"updates", injected.outageProgress.updates},
                {"stalls", injected.outageProgress.stalls},
                {"pacing_idles", injected.outageProgress.pacingIdles},
                {"first_next_tick", injected.outageProgress.firstNextTick},
                {"last_next_tick", injected.outageProgress.lastNextTick},
                {"first_confirmed_tick", injected.outageProgress.firstConfirmedTick},
                {"last_confirmed_tick", injected.outageProgress.lastConfirmedTick},
                {"prediction_max_ticks", injected.outageProgress.predictionMaxTicks}}},
              {"residence_p50_ms", injected.residenceP50Ms},
              {"residence_p95_ms", injected.residenceP95Ms},
              {"residence_max_ms", injected.residenceMaxMs}}}};
}

struct ProbeSubsystem {
    std::string name;
    std::optional<NativeStateDigest::Digest> digest;
    std::string unavailable;
};

constexpr usize kMaxSubsystems = 100;

std::string subsystemName(usize index, std::string_view owner) {
    return std::format("{:02}-{}", index, owner);
}

std::vector<std::string> subsystemNames(const PlayScene::NativeDigestProfile& profile) {
    require(profile.samples.size() <= kMaxSubsystems, "Too many native digest owners to name");
    std::vector<std::string> names;
    names.reserve(profile.samples.size());
    for (usize index = 0; index < profile.samples.size(); ++index) {
        names.push_back(subsystemName(index, profile.samples[index].owner));
    }
    return names;
}

std::vector<ProbeSubsystem> subsystemsOf(const PlayScene::NativeDigestProfile& profile,
                                         std::span<const std::string> names) {
    std::vector<ProbeSubsystem> result;
    result.reserve(names.size());
    for (usize index = 0; index < names.size(); ++index) {
        ProbeSubsystem subsystem{names[index], std::nullopt, {}};
        if (index >= profile.samples.size() ||
            subsystemName(index, profile.samples[index].owner) != names[index]) {
            subsystem.unavailable = "the native digest stopped before this owner";
        } else if (const auto& digest = profile.samples[index].runningDigest) {
            subsystem.digest = digest;
        } else {
            subsystem.unavailable = "the owner refused its native state or resources";
        }
        result.push_back(std::move(subsystem));
    }
    return result;
}

usize compressedSize(std::span<const u8> bytes) {
    require(!bytes.empty() && bytes.size() <= LZ4_MAX_INPUT_SIZE, "Out of range compression size");
    const auto input = static_cast<int>(bytes.size());
    std::vector<char> output(static_cast<usize>(LZ4_compressBound(input)));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const int size = LZ4_compress_default(reinterpret_cast<const char*>(bytes.data()),
                                          output.data(), input, static_cast<int>(output.size()));
    require(size > 0, "Journal compression failed");
    return static_cast<usize>(size);
}

void run(const test::ProbeOptions& options) {
    if (!options.figures.empty()) {
        test::LoadTimingCommand::execute(options.assets, options.figures);
        return;
    }
    const test::ProbeWorkloadFactory workload(options);
    GameConfig config;
    config.timing.tickRate = 60;
    MechanicCatalog mechanics;
    registerCompiledMechanics(mechanics);
    for (const std::string& id : options.mechanics) {
        require(mechanics.find(id) != nullptr, "This build carries no mechanic " + id);
        config.game.mechanics[id] = true;
    }
    LevelCatalog levels;
    StringTable strings;
    require(levels.load(options.assets), "Native level catalog missing");
    require(strings.load(options.data / "text", "en"), "Shipped text missing");
    const std::string assetsDigest = assetDigest(options.assets);
    const std::string dataDigest = assetDigest(options.data);
    const std::string configuration = config.toJson();
    const auto configBytes =
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        std::span{reinterpret_cast<const u8*>(configuration.data()), configuration.size()};
    test::FakeRenderDevice device;
    device.recordDraws = false;
    GameServices context;
    context.config = &config;
    context.levels = &levels;
    context.mechanics = &mechanics;
    context.strings = &strings;
    context.unpackedRoot = options.assets;
    if (!options.record.empty() || !options.follow.empty()) {
        std::string error;
        const auto inputs = NativeOnlineIdentity::snapshot(strings, &error);
        require(inputs.has_value(), error);
        const auto identity = NativeOnlineIdentity::capture(*inputs, &error);
        require(identity.has_value() && NativeOnlineIdentity::numericMatches(*inputs),
                error.empty() ? "Native runtime identity changed" : error);
        const Json contract{{"assets", assetsDigest},
                            {"data", dataDigest},
                            {"config", digest(configBytes)},
                            {"runtime", identity->runtime},
                            {"language", identity->language}};
        AudioMixer mixer{48000};
        SoundPlayer sounds{mixer};
        context.sounds = &sounds;
        config.camera.horizontalFovDegrees += static_cast<f32>(options.fovOffset);
        const auto report =
            !options.record.empty()
                ? test::StageChainProbeBuilder::record(device, context, options, contract,
                                                       compressedSize)
                : test::StageFollowerFacade::follow(device, context, options, contract);
        std::cout << report.dump() << '\n';
        return;
    }
    const auto level = test::ProbeOptionsBuilder::stage(levels, options.stage);
    require(level.has_value(), "Requested stage missing from native catalog");
    LevelWorld world;
    require(world.load(device, options.assets, *level), "Could not load native stage");
    f32 stopTimeTotal = 0;
    std::vector<PartyMember> party;
    for (u32 seat = 0; seat < options.players; ++seat) {
        CharacterSave character;
        character.name = "PROBE";
        character.character = static_cast<s32>(seat);
        character.color = static_cast<s32>(seat);
        character.progress().health = static_cast<s32>(options.health);
        character.progress().inventory.addKeys(9);
        character.progress().inventory.addPotions(static_cast<s32>(seat + 1), 9);
        party.push_back({static_cast<s32>(seat), character});
    }
    PlayScene scene;
    PlayOptions openOptions;
    openOptions.welcome = false;
    require(
        scene.open(device, context, world, party, openOptions, {.stopTimeTotal = &stopTimeTotal}),
        "Could not open native scene");
    std::ofstream report(options.report, std::ios::binary);
    require(report.is_open(), "Could not open report");
    const auto write = [&](const Json& row) {
        report << row.dump() << '\n';
        require(report.good(), "Could not write report");
    };
    const std::string configDigest = digest(configBytes);
    if (!options.networkRole.empty()) {
        std::string identityError;
        const auto identityInputs = NativeOnlineIdentity::snapshot(strings, &identityError);
        require(identityInputs.has_value(), identityError);
        const auto identity = NativeOnlineIdentity::capture(*identityInputs, &identityError);
        require(identity.has_value() && NativeOnlineIdentity::numericMatches(*identityInputs),
                identityError.empty() ? "Native runtime identity changed" : identityError);
        const std::string contract = Json{
            {"assets", assetsDigest},
            {"data", dataDigest},
            {"runtime", identity->runtime},
            {"language", identity->language},
            {"config", configDigest},
            {"stage", options.stage},
            {"ticks", options.ticks},
            {"workload", options.workload},
            {"delay", options.inputDelay},
            {"aim", options.aim},
            {"health", options.health},
            {"network_path", options.networkPath},
            {"players", options.players},
            {"impairment", impairmentConfig(options.impairment)},
            {"protocol",
             "native-rollback-probe-v4"}}.dump();
        const auto contractBytes =
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
            std::span{reinterpret_cast<const u8*>(contract.data()), contract.size()};
        auto network = std::make_unique<test::NativeProbeLink>(
            options.networkRole == "host", options.ticket, digest(contractBytes),
            static_cast<u8>(options.inputDelay), scene, static_cast<u8>(options.players),
            static_cast<u8>(options.networkPeer), options.impairment,
            options.networkPath == "relay");
        write({{"type", "metadata"},
               {"schema", 2},
               {"simulation", "NativeRollbackDriver"},
               {"stage", options.stage},
               {"ticks", options.ticks},
               {"players", options.players},
               {"tick_rate", 60},
               {"render_every", options.renderEvery},
               {"workload", options.workload},
               {"input_version", 1},
               {"input_delivery", "iroh-rollback"},
               {"input_delay", options.inputDelay},
               {"network_path", options.networkPath},
               {"initialization", "native-defaults-v1"},
               {"assets_digest", assetsDigest},
               {"data_digest", dataDigest},
               {"config_digest", configDigest},
               {"runtime_digest", identity->runtime},
               {"complete_state", false},
               {"subsystems", {"audio", "events", "inputs", "native_scene_and_control"}},
               {"unobserved", {"Rendered pixels", "Physical audio and controller output"}},
               {"agreement_schema", "native-scene-and-control-v1"},
               {"impairment", impairmentConfig(options.impairment)}});
        const Mat4 projection = glm::ortho(0.0f, 640.0f, 448.0f, 0.0f, -1.0f, 1.0f);
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds{60 + options.ticks / 30};
        while (network->completed() < options.ticks) {
            require(std::chrono::steady_clock::now() < deadline, "Native rollback probe timed out");
            const auto result = network->frame(options.ticks, [&](u64 tick, u8 seat) {
                return workload.journal(static_cast<u32>(tick))[seat];
            });
            for (const auto& confirmed : result.confirmed) {
                const auto& frame = confirmed.frame;
                const auto commands = std::span{frame.input.commands}.first(options.players);
                const auto bytes = InputPacket::encode(commands);
                require(bytes.has_value() && frame.audio.has_value(),
                        "Confirmed native report lacks input or audio");
                write({{"type", "tick"},
                       {"tick", frame.tick},
                       {"input_digest", digest(*bytes)},
                       {"event_digest", eventDigest(frame.journal)},
                       {"audio_digest", audioDigest(*frame.audio)}});
                if (confirmed.digest) {
                    write({{"type", "confirmed"},
                           {"tick", frame.tick},
                           {"digest", hex(*confirmed.digest)}});
                }
            }
            if (result.advanced && options.renderEvery != 0 &&
                result.simulatedThrough % options.renderEvery == 0) {
                require(device.beginFrame(), "Headless frame refused");
                scene.render(device, projection, 640, 448, false, 0.5f);
                device.endFrame();
            }
        }
        const auto final = network->finalDigest();
        network->finish();
        write({{"type", "complete"},
               {"ticks", options.ticks},
               {"last_tick", options.ticks},
               {"native_digest", hex(final)},
               {"metrics", networkMetrics(network->metrics())}});
        report.close();
        require(!report.fail(), "Could not finish native rollback report");
        return;
    }
    const Mat4 projection = glm::ortho(0.0f, 640.0f, 448.0f, 0.0f, -1.0f, 1.0f);
    std::vector<std::string> names;
    u32 readyTicks = 0;
    u32 movedTicks = 0;
    usize mostEnemies = 0;
    usize mostProjectiles = 0;
    std::vector<f64> updateTimes;
    std::vector<f64> observationTimes;
    std::vector<f64> renderTimes;
    std::vector<f64> enemySaveTimes;
    std::vector<f64> enemyRestoreTimes;
    auto enemySaved = options.enemyRoundtrip ? std::make_unique<Enemies::LocalSnapshot>() : nullptr;
    if (!options.timings.empty()) {
        updateTimes.reserve(options.ticks);
        observationTimes.reserve(options.ticks);
        renderTimes.reserve(options.ticks);
        if (enemySaved) {
            enemySaveTimes.reserve(options.ticks);
            enemyRestoreTimes.reserve(options.ticks);
        }
    }
    for (u32 tick = 1; tick <= options.ticks; ++tick) {
        const auto measure = [&](std::vector<f64>& samples, const auto& operation) {
            if (options.timings.empty() || tick <= options.timingWarmup) {
                operation();
                return;
            }
            const auto started = std::chrono::steady_clock::now();
            operation();
            const f64 elapsed =
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - started)
                    .count();
            samples.push_back(elapsed);
        };
        const auto commands = workload.journal(tick);
        const auto bytes = InputPacket::encode(commands);
        require(bytes.has_value(), "Invalid journal input");
        PlayScene::Inputs inputs;
        for (const auto& command : commands) {
            inputs[command.seat] = SessionInputs::playInput(command);
        }
        const Vec3 before = scene.actor(0)->position();
        PlayOutcome outcome = PlayOutcome::Running;
        measure(updateTimes, [&] { outcome = scene.update(1.0 / 60, inputs); });
        require(outcome == PlayOutcome::Running,
                "Scene requested travel or ended; campaign transitions are not exercised yet");
        if (enemySaved) {
            bool saved = false;
            bool restored = false;
            measure(enemySaveTimes, [&] { saved = scene.enemies().saveLocal(*enemySaved); });
            require(saved, "Local enemy save refused");
            measure(enemyRestoreTimes,
                    [&] { restored = test::OpponentsSeam(scene).restoreEnemies(*enemySaved); });
            require(restored, "Local enemy restore refused");
        }
        readyTicks += scene.spawning() ? 0U : 1U;
        movedTicks += before == scene.actor(0)->position() ? 0U : 1U;
        mostEnemies = std::max(mostEnemies, scene.enemies().count());
        mostProjectiles = std::max(mostProjectiles, scene.combat().missiles().count());
        if (options.renderEvery != 0 && tick % options.renderEvery == 0) {
            measure(renderTimes, [&] {
                require(device.beginFrame(), "Headless frame refused");
                scene.render(device, projection, 640, 448, false, 0.5f);
                device.endFrame();
            });
        }
        PlayScene::NativeDigestProfile profile;
        measure(observationTimes,
                [&] { static_cast<void>(scene.nativeAgreementDigest(&profile)); });
        if (tick == 1) {
            names = subsystemNames(profile);
            write({{"type", "metadata"},
                   {"schema", 1},
                   {"simulation", "PlayScene::update"},
                   {"stage", options.stage},
                   {"ticks", options.ticks},
                   {"players", options.players},
                   {"tick_rate", 60},
                   {"render_every", options.renderEvery},
                   {"workload", options.workload},
                   {"input_version", 1},
                   {"input_delivery", "local"},
                   {"input_delay", options.inputDelay},
                   {"initialization", "native-defaults-v1"},
                   {"assets_digest", assetsDigest},
                   {"data_digest", dataDigest},
                   {"config_digest", configDigest},
                   {"complete_state", false},
                   {"unobserved", Json::array()},
                   {"subsystems", names}});
        }
        Json hashes = Json::object();
        Json unavailable = Json::object();
        for (const auto& subsystem : subsystemsOf(profile, names)) {
            if (subsystem.digest) {
                hashes[subsystem.name] = hex(*subsystem.digest);
            } else {
                unavailable[subsystem.name] = subsystem.unavailable;
            }
        }
        write({{"type", "tick"},
               {"tick", tick},
               {"input_digest", digest(*bytes)},
               {"subsystems", hashes},
               {"unavailable", unavailable}});
    }
    write({{"type", "complete"}, {"ticks", options.ticks}, {"last_tick", options.ticks}});
    report.close();
    require(!report.fail(), "Could not finish report");
    if (!options.timings.empty()) {
        const auto summary = [](std::span<const f64> samples) -> Json {
            const auto value = test::summarizeNativeTimings(samples);
            if (!value) {
                require(samples.empty(), "Invalid measured timing");
                return nullptr;
            }
            return {{"samples", value->samples}, {"mean", value->mean},
                    {"p50", value->p50},         {"p95", value->p95},
                    {"p99", value->p99},         {"maximum", value->maximum}};
        };
        const Json timings{{"schema", 1},
                           {"units", "milliseconds"},
                           {"simulation", "PlayScene::update"},
                           {"tick_rate", 60},
                           {"stage", options.stage},
                           {"players", options.players},
                           {"workload", options.workload},
                           {"input_delivery", "local"},
                           {"assets_digest", assetsDigest},
                           {"data_digest", dataDigest},
                           {"config_digest", configDigest},
                           {"ticks", options.ticks},
                           {"warmup_ticks", options.timingWarmup},
                           {"render_every", options.renderEvery},
                           {"headless", true},
                           {"ready_ticks", readyTicks},
                           {"moved_ticks", movedTicks},
                           {"most_enemies", mostEnemies},
                           {"most_projectiles", mostProjectiles},
                           {"update", summary(updateTimes)},
                           {"diagnostic_observation", summary(observationTimes)},
                           {"headless_render", summary(renderTimes)},
                           {"enemy_pool_roundtrip",
                            {{"enabled", options.enemyRoundtrip},
                             {"save", summary(enemySaveTimes)},
                             {"restore", summary(enemyRestoreTimes)}}},
                           {"save", nullptr},
                           {"restore", nullptr},
                           {"replay", nullptr},
                           {"complete_rewind", false}};
        std::ofstream timingReport(options.timings, std::ios::binary);
        require(timingReport.is_open(), "Could not open timing report");
        timingReport << timings.dump(2) << '\n';
        timingReport.close();
        require(!timingReport.fail(), "Could not finish timing report");
    }
    scene.close();
    std::cout << "Native simulation report: " << options.report << '\n';
    std::cout << "Native workload: ready_ticks=" << readyTicks << " moved_ticks=" << movedTicks
              << " most_enemies=" << mostEnemies << " most_player_projectiles=" << mostProjectiles
              << '\n';
}
}

// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    try {
        std::string numericError;
        if (!NativeOnlineIdentity::prepareProcessNumeric(&numericError)) {
            throw std::runtime_error(numericError);
        }
        const auto args = std::span{argv, static_cast<usize>(argc)}.subspan(1);
        if (args.size() == 1 && std::string_view(args.front()) == "--help") {
            std::cout << test::ProbeOptionsBuilder::usage();
            return 0;
        }
        const std::vector<std::string_view> options(args.begin(), args.end());
        run(test::ProbeOptionsBuilder::parse(options));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Native simulation probe failed: " << error.what() << '\n';
        return 1;
    }
}
