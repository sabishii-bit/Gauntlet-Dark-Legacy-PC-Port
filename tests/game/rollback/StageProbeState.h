#pragma once

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/Sha256.h"
#include "engine/render/RenderDevice.h"

#include "game/level/LevelWorld.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativeRollbackDriver.h"
#include "game/online/StageOpeningBuilder.h"
#include "game/rollback/NativeProbeTiming.h"

namespace gdl::test::stage_probe {
using Driver = game::NativeRollbackDriver;
using Opening = game::StageOpeningBuilder::Opening;
using Digest = NativeStateDigest::Digest;
using Profile = game::PlayScene::NativeDigestProfile;
using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;

inline void ensure(bool ok, const std::string& reason) {
    if (!ok) {
        throw std::runtime_error(reason);
    }
}

inline f64 elapsed(Clock::time_point start) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - start).count();
}

inline Json summary(std::span<const f64> samples) {
    const auto value = summarizeNativeTimings(samples);
    if (!value) {
        return nullptr;
    }
    return {{"samples", value->samples}, {"mean", value->mean}, {"p50", value->p50},
            {"p95", value->p95},         {"p99", value->p99},   {"maximum", value->maximum}};
}

inline std::string hexDigest(const Digest& bytes) {
    constexpr std::string_view kHex = "0123456789abcdef";
    std::string result;
    for (const u8 byte : bytes) {
        result += kHex[byte >> 4];
        result += kHex[byte & 15];
    }
    return result;
}

inline std::string checksum(std::span<const u8> bytes) {
    Sha256 hash;
    hash.update(bytes);
    return hash.hex();
}

inline game::MatchContext matchFor(const game::LevelCatalog& catalog, const Opening& opening,
                                   u64 epoch) {
    game::MatchContext context;
    context.epoch = epoch;
    context.scene = game::NativeOnlinePlay::sceneId(catalog, opening.stage).value();
    context.inputLead = 0;
    for (const auto& member : opening.members) {
        const auto seat = static_cast<usize>(member.player);
        ensure(seat < context.owners.size() && context.owners[seat] == 0, "Invalid stage seating");
        context.owners[seat] = 1;
        context.grants[seat] = 1;
    }
    return context;
}

struct StageProbeState {
    game::LevelWorld world;
    game::PlayScene scene;
    Driver driver;

    StageProbeState() = default;
    StageProbeState(const StageProbeState&) = delete;
    StageProbeState& operator=(const StageProbeState&) = delete;
    StageProbeState(StageProbeState&&) = delete;
    StageProbeState& operator=(StageProbeState&&) = delete;

    void open(game::StageOpeningBuilder& stages, const Opening& opening,
              const game::MatchContext& context, bool follower) {
        game::StageOpeningBuilder::Seating seating;
        if (!follower) {
            seating = {game::MatchContext::seatsOf(context.owners).bits(), 0};
        }
        ensure(stages.build(opening, seating, world, scene), "Stage opening failed");
        if (follower) {
            scene.holdMusic(true);
        }
        ensure(scene.nativePresentationReady() && scene.beginRecordedAudio(context.epoch) &&
                   driver.bind(scene, context, 1, Driver::AudioMode::Required),
               "Recorded audio or rollback binding refused");
    }

    ~StageProbeState() {
        driver.clear();
        scene.endRecordedAudio();
        scene.close();
    }

    Digest live(Profile* profile = nullptr) {
        const auto native = scene.nativeAgreementDigest(profile);
        ensure(native.has_value(), "Live native digest refused");
        return Driver::agreementDigest(*native, driver.control());
    }

    Digest saved(game::PlayScene::LocalSnapshot& snapshot) {
        ensure(scene.saveLocal(snapshot), "Local stage save refused");
        const auto native = scene.nativeLocalDigest(snapshot);
        ensure(native.has_value(), "Saved native digest refused");
        return Driver::agreementDigest(*native, driver.control());
    }

    void render(RenderDevice& device, u64 tick, u32 every) {
        if (every != 0 && tick % every == 0) {
            ensure(device.beginFrame(), "Headless frame refused");
            scene.render(device, glm::ortho(0.0f, 640.0f, 448.0f, 0.0f, -1.0f, 1.0f), 640, 448,
                         false, 0.5f);
            device.endFrame();
        }
    }
};

class StageRowObserver {
public:
    void open(const std::filesystem::path& path, const Json& record, u32 renderEvery) {
        ensure(!std::filesystem::exists(path), "Stage observation file already exists");
        m_file.exceptions(std::ios::badbit | std::ios::failbit);
        m_file.open(path, std::ios::binary);
        const auto& identity = record.at("identity");
        m_metadata = {{"type", "metadata"},
                      {"schema", 1},
                      {"simulation", "NativeRollbackDriver"},
                      {"stage", record.at("stage")},
                      {"ticks", record.at("ticks")},
                      {"players", record.at("players")},
                      {"tick_rate", 60},
                      {"render_every", renderEvery},
                      {"workload", record.at("workload")},
                      {"input_version", 1},
                      {"input_delivery", "journal"},
                      {"input_delay", 0},
                      {"initialization", "stage-opening-v1"},
                      {"assets_digest", identity.at("assets")},
                      {"data_digest", identity.at("data")},
                      {"config_digest", identity.at("config")},
                      {"complete_state", false},
                      {"unobserved", Json::array()}};
    }

    void write(u64 tick, const Profile& profile, const Digest& agreement,
               const game::EpochInputJournal& journal) {
        std::vector<game::InputCommand> frame;
        const auto recorded = journal.frame(tick);
        ensure(static_cast<bool>(recorded), "Missing recorded frame");
        for (const auto& command : *recorded) {
            if (command.tick != 0) {
                frame.push_back(command);
            }
        }
        const auto bytes = game::InputPacket::encode(frame);
        ensure(bytes.has_value(), "Cannot encode observed frame");
        Json owners = Json::object();
        usize index = 0;
        for (const auto& sample : profile.samples) {
            ensure(sample.runningDigest.has_value(), "Incomplete native owner observation");
            owners[std::format("{:02}-{}", index++, sample.owner)] =
                hexDigest(*sample.runningDigest);
        }
        owners[std::format("{:02}-agreement", index)] = hexDigest(agreement);
        if (tick == 1) {
            auto& names = m_metadata["subsystems"];
            for (auto it = owners.begin(); it != owners.end(); ++it) {
                names.push_back(it.key());
            }
            m_file << m_metadata.dump() << '\n';
        }
        const Json row{{"type", "tick"},
                       {"tick", tick},
                       {"input_digest", checksum(*bytes)},
                       {"subsystems", owners},
                       {"unavailable", Json::object()}};
        m_file << row.dump() << '\n';
    }

    void finish(u64 ticks) {
        ensure(m_metadata.at("ticks") == ticks, "Early terminal in owner observation run");
        m_file << Json{{"type", "complete"}, {"ticks", ticks}, {"last_tick", ticks}}.dump() << '\n';
        m_file.close();
    }

private:
    std::ofstream m_file;
    Json m_metadata;
};
}
