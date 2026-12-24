#include "game/level/LFAdmission.h"

#include <array>
#include <algorithm>
#include <map>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "engine/core/Strings.h"
#include "engine/io/ByteReader.h"
#include "engine/io/File.h"
#include "engine/core/Types.h"

#include "game/level/LFCampaign.h"
#include "game/level/LFDecoder.h"
#include "game/level/LFStockSnapshot.h"

namespace gdl::game {
namespace {
namespace fs = std::filesystem;
// All donor names are from the pinned local catalog. Never join an authored
// string to the snapshot. Only independent read handles cross into the child.
struct Donors {
    std::map<std::string, fs::path> files;
    std::vector<fs::path> levels;
    std::vector<fs::path> descriptors;

    explicit Donors(const LFStockSnapshot& base) {
        for (u32 i = 0; i < LFBaseCatalog::kFileCount; ++i) {
            if (base.path(i).empty()) {
                continue;
            }
            const auto& name = base.catalog().file(i)->path;
            files.emplace(name, base.path(i));
            if (name.starts_with("levels/") && name.ends_with("/worlds.ps2")) {
                levels.push_back(base.path(i));
            } else if (name.starts_with("wdata/") && name.ends_with(".wad")) {
                descriptors.push_back(base.path(i));
            }
        }
    }

    fs::path find(const std::string& name) const {
        const auto it = files.find(toLowerAscii(name));
        return it == files.end() ? fs::path{} : it->second;
    }

    bool resolve(LFStage& stage) const {
        for (const auto& [index, exit] : stage.exits) {
            if (exit.stockRoute && (find(exit.destination.directory + "/worlds.ps2").empty() ||
                                    find("wdata/" + exit.destination.realm + ".wad").empty())) {
                return false;
            }
        }
        if (stage.authoredScene()) {
            return true;
        }
        const auto& ref = stage.ref;
        if (find(ref.directory + "/worlds.ps2").empty() ||
            find("wdata/" + ref.realm + ".wad").empty()) {
            return false;
        }
        for (const auto* name : {"anim.ps2", "objects.ngc", "textures.ngc"}) {
            const auto original = find(ref.items + "/" + name);
            if (original.empty() || !fs::equivalent(original, stage.root / "items" / name)) {
                return false;
            }
        }
        stage.originalItems = readU32LE(readFile(find(ref.directory + "/worlds.ps2")), 80);
        if (find(ref.ownItems + "/anim.ps2").empty()) {
            return true;
        }
        if (stage.ownItems || !fs::create_directory(stage.root / "own")) {
            return false;
        }
        for (const auto* name : {"anim.ps2", "objects.ngc", "textures.ngc"}) {
            const auto original = find(ref.ownItems + "/" + name);
            if (original.empty()) {
                return false;
            }
            fs::create_hard_link(original, stage.root / "own" / name);
        }
        stage.ownItems = true;
        return true;
    }
};

std::string qualify(LFDecoder& decoder, const LFStage& stage, const LFStockSnapshot& base,
                    const Donors& donors) {
    const bool tower = stage.ref.isTower();
    const auto scene = stage.root / "scene";
    const auto original = stage.native && !stage.authoredScene()
        ? donors.find(stage.ref.directory + "/worlds.ps2")
        : base.path(stage.authoredScene() ? 2477 : stage.stockScene() + 3);
    std::vector<fs::path> files{scene / "worlds.ps2", original,
        scene / "objects.ngc", scene / "textures.ngc", stage.root / "stage.wad",
        stage.native && !stage.authoredScene() ? donors.find("wdata/" + stage.ref.realm + ".wad")
                                       : base.path(315)};
    const auto role = stage.authoredScene() ? 2 : tower ? 0 : 1;
    if (stage.native) {
        files.push_back(stage.animated ? scene / "anim.ps2" : fs::path{});
        for (const auto* bank : {"items", "own"}) {
            const auto dir = stage.root / bank;
            for (const auto* file : {"objects.ngc", "textures.ngc", "anim.ps2"}) {
                files.push_back(fs::exists(dir) ? dir / file : fs::path{});
            }
        }
        // Separate the variable-length descriptor and item donor lists.
        if (stage.authoredScene()) {
            files.insert(files.end(), donors.descriptors.begin(), donors.descriptors.end());
        }
        files.emplace_back();
        files.insert(files.end(), donors.levels.begin(), donors.levels.end());
    }
    unsigned code = 1;
    const int profile = !stage.native ? 0 : stage.stockRoutes && !stage.authoredScene() ? 6 : 3;
    auto error = decoder.run(role + profile, stage.worldIndex, files, code);
    if (!error.empty()) {
        return error;
    }
    if (code != 0) {
        switch (static_cast<LFDecoderFailure>(code)) {
        case LFDecoderFailure::Descriptor:
            return "Check WAD source and level row in " + stage.ref.name;
        case LFDecoderFailure::Controller:
            return "Restore native controllers and exit tags in " + stage.ref.name;
        case LFDecoderFailure::Rotator:
            return "Check decorative spin target, speed and controller in " + stage.ref.name;
        case LFDecoderFailure::Motion:
            return "Check animation keys and targets in " + stage.ref.name;
        case LFDecoderFailure::Bank:
            return "Check native item bank in " + stage.ref.name;
        case LFDecoderFailure::Art:
            return "Check native scene art in " + stage.ref.name;
        case LFDecoderFailure::Topology:
            return "Check world geometry, links and motion in " + stage.ref.name;
        case LFDecoderFailure::Definition:
            return "Check stock item source in " + stage.ref.name;
        case LFDecoderFailure::SwitchRecord:
            return "Check the native switch preset in " + stage.ref.name;
        case LFDecoderFailure::SwitchTarget:
            return "Check switch targets and collision in " + stage.ref.name;
        case LFDecoderFailure::SwitchMotion:
            return "Check switch settings and travel in " + stage.ref.name;
        case LFDecoderFailure::MoverFlag:
            return "Check moving flags on switch targets in " + stage.ref.name;
        case LFDecoderFailure::GameplayItem:
            return "Restore the pickup or enemy preset in " + stage.ref.name;
        default:
            return "Check native data in " + stage.ref.name + " (" +
                   std::to_string(code) + ")";
        }
    }
    return {};
}
}

std::string qualifyLFStages(std::vector<LFStage>& stages, const LFStockSnapshot& base,
                            const fs::path& scratch) {
    LFDecoder decoder;
    if (!decoder.prepare(scratch)) {
        return "Cannot prepare isolated decoder";
    }
    const auto start = std::chrono::steady_clock::now();
    const Donors donors(base);
    for (auto& stage : stages) {
        if (stage.native) {
            if (!donors.resolve(stage)) {
                return "Restore the original level and realm bank in " + stage.ref.name;
            }
        } else {
            const auto bank = stage.root / "items";
            const u32 index = stage.ref.isTower() ? 192U : 162U;
            if (!fs::equivalent(bank / "anim.ps2", base.path(index)) ||
                !fs::equivalent(bank / "objects.ngc", base.path(index + 1)) ||
                !fs::equivalent(bank / "textures.ngc", base.path(index + 2))) {
                return "Unsupported item bank";
            }
            if (stage.authoredScene()) {
                if (stage.animated) {
                    return "Unsupported authored animation";
                }
            } else {
                const u32 n = stage.stockScene();
                const auto dir = stage.root / "scene";
                if (!stage.animated || !fs::equivalent(dir / "anim.ps2", base.path(n)) ||
                    !fs::equivalent(dir / "objects.ngc", base.path(n + 1)) ||
                    !fs::equivalent(dir / "textures.ngc", base.path(n + 2)) ||
                    !fs::equivalent(stage.root / "stage.wad", base.path(stage.ref.isTower() ? 2476 : 2477))) {
                    return "Unsupported replacement art or descriptor";
                }
            }
        }
        auto error = qualify(decoder, stage, base, donors);
        if (!error.empty()) {
            return error;
        }
        if (std::chrono::steady_clock::now() - start > std::chrono::seconds(600)) {
            return "Aggregate decoder budget exhausted";
        }
    }
    return {};
}
}
