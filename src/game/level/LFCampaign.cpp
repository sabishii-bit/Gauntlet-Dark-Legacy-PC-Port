#include "game/level/LFCampaign.h"

#include <bit>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/core/Error.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "game/level/LFAdmission.h"
#include "game/level/LFInstall.h"
#include "game/level/LFNativeStage.h"
#include "game/level/LFPackage.h"
#include "game/config/LFJson.h"
#include "game/level/LFStockSnapshot.h"

namespace gdl::game {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Kind = LFResourceKind;
using Result = Expected<std::unique_ptr<LFCampaign>, std::string>;

Unexpected<std::string> refuse(std::string reason) {
    return Unexpected(std::move(reason));
}

/** Files are named by the staging owner. A direct reference never reopens the installation. */
class Staging final : public LFResourceOutput {
public:
    Staging(const LFStockSnapshot& base, fs::path root) : m_base(base), m_root(std::move(root)) {}

    bool reference(const LFResource& resource, u32 index) override {
        return m_files.emplace(resource.id, File{resource.kind, m_base.path(index)}).second;
    }

    bool append(const LFResource& resource, std::span<const u8> bytes) override {
        if (!m_stream.is_open()) {
            const auto file = m_root / std::to_string(m_files.size());
            if (!m_files.emplace(resource.id, File{resource.kind, file}).second) {
                return false;
            }
            m_stream.open(file, std::ios::binary | std::ios::noreplace);
            m_remaining = resource.length;
        }
        m_stream.write(std::bit_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
        m_remaining -= bytes.size();
        if (m_remaining == 0) {
            m_stream.close();
        }
        return m_stream.good();
    }

    /** Only this private, same-volume tree contains links. All sources are frozen after
     * reconstruction. No path component or file operation comes from package data. */
    bool bind(const Json& id, Kind kind, const fs::path& target) {
        const auto* key = id.get_ptr<const std::string*>();
        if (!key) {
            return false;
        }
        const auto found = m_files.find(*key);
        if (found == m_files.end() || found->second.kind != kind) {
            return false;
        }
        fs::create_hard_link(found->second.path, target);
        found->second.used = true;
        return true;
    }

    bool restore(const LFEnvelope& envelope, const fs::path& prepared) {
        for (const auto& resource : envelope.resources) {
            if (resource.kind == Kind::Preview) {
                continue;
            }
            const auto& piece = resource.pieces.front();
            if (resource.pieces.size() == 1 && piece.op == LFPiece::Op::Copy) {
                const auto* file = m_base.catalog().file(piece.fileIndex);
                if (!file || piece.offset > file->size || piece.length > file->size - piece.offset) {
                    return false;
                }
                if (piece.length == file->size) {
                    std::string hex;
                    constexpr std::string_view kDigits = "0123456789abcdef";
                    for (const auto b : file->digest) {
                        hex.push_back(kDigits[b >> 4]);
                        hex.push_back(kDigits[b & 15]);
                    }
                    if (hex != resource.sha256 || !reference(resource, piece.fileIndex)) {
                        return false;
                    }
                    continue;
                }
            }
            const auto file = m_root / resource.id;
            if (!LFInstall::copy(prepared / resource.id, file, resource.length, resource.sha256) ||
                !m_files.emplace(resource.id, File{resource.kind, file}).second) {
                return false;
            }
        }
        return true;
    }

    void retain(const fs::path& prepared) const {
        for (const auto& [id, file] : m_files) {
            if (file.path.parent_path() == m_root) {
                fs::create_hard_link(file.path, prepared / id);
            }
        }
    }

    bool complete() const {
        return std::ranges::all_of(m_files, [](const auto& file) { return file.second.used; });
    }

private:
    struct File {
        Kind kind;
        fs::path path;
        bool used = false;
    };
    const LFStockSnapshot& m_base;
    fs::path m_root;
    std::map<std::string, File> m_files;
    std::ofstream m_stream;
    usize m_remaining = 0;
};

bool fields(const Json& record, std::initializer_list<const char*> names) {
    return record.is_object() && record.size() == names.size() &&
           std::ranges::all_of(names, [&](const char* key) { return record.contains(key); });
}

bool identityField(const Json& value) {
    return value.is_string() && lf::validId(value.get_ref<const std::string&>());
}

bool label(const Json& value) {
    return value.is_string() && lf::displayText(value.get_ref<const std::string&>(), 128, true);
}

bool indexValue(const Json& value) {
    return value.is_number_unsigned() && value.get<u64>() <= 2'147'483'647;
}

bool light(const Json& value, LFStage& stage) {
    if (!fields(value, {"lightId", "name", "type", "position", "rotationRadians", "scale",
                        "color", "intensity", "range", "innerRadius", "falloff",
                        "innerConeDegrees", "outerConeDegrees", "width", "height", "mode",
                        "enabled", "castShadows"}) ||
        !identityField(value["lightId"]) || !label(value["name"]) || !value["enabled"].is_boolean() ||
        !value["castShadows"].is_boolean()) {
        return false;
    }
    static constexpr std::array kKinds{"ambient", "directional", "point", "spot", "rectangle",
                                       "disc", "line"};
    const auto& type = value["type"];
    const auto& mode = value["mode"];
    if (!std::ranges::any_of(kKinds, [&](const char* kind) { return type == kind; }) ||
        (mode != "baked" && mode != "stationary" && mode != "movable")) {
        return false;
    }
    for (const auto* field : {"position", "rotationRadians", "scale", "color"}) {
        const auto& vector = value[field];
        if (!vector.is_array() || vector.size() != 3 ||
            !std::ranges::all_of(vector, [](const Json& v) { return v.is_number(); })) {
            return false;
        }
    }
    for (const auto* field : {"intensity", "range", "innerRadius", "falloff", "innerConeDegrees",
                              "outerConeDegrees", "width", "height"}) {
        if (!value[field].is_number()) {
            return false;
        }
    }
    if (mode != "baked" && value["enabled"].get<bool>()) {
        if (!stage.native || mode != "stationary" || type != "point" ||
            value["castShadows"].get<bool>() || value["innerRadius"] != 0 ||
            value["falloff"] != 2 || stage.points.size() >= WorldLighting::kMostPoints) {
            return false;
        }
        PointLight point;
        point.radius = value["range"].get<f32>();
        point.intensity = value["intensity"].get<f32>();
        const bool photometry = point.radius > 0 && point.radius < 32768 &&
                                point.intensity >= 0 && point.intensity < 32768;
        if (!photometry) {
            return false;
        }
        for (int axis = 0; axis < 3; ++axis) {
            point.position[axis] = value["position"][axis].get<f32>();
            point.color[axis] = value["color"][axis].get<f32>();
            const bool inBounds = std::abs(point.position[axis]) < 32768 &&
                                  point.color[axis] >= 0 && point.color[axis] <= 1;
            if (!inBounds) {
                return false;
            }
        }
        stage.points.push_back(point);
    }
    return true;
}

bool bindArt(const Json& art, Staging& files, const fs::path& directory, bool scene) {
    if (scene ? !fields(art, {"worlds", "objects", "textures", "anim"})
              : !fields(art, {"objects", "textures", "anim"})) {
        return false;
    }
    fs::create_directory(directory);
    return (!scene || files.bind(art["worlds"], Kind::Worlds, directory / "worlds.ps2")) &&
           files.bind(art["objects"], Kind::Objects, directory / "objects.ngc") &&
           files.bind(art["textures"], Kind::Textures, directory / "textures.ngc") &&
           ((scene && art["anim"].is_null()) ||
            files.bind(art["anim"], Kind::Anim, directory / "anim.ps2"));
}

bool coordinates(const Json& value, Vec3& out) {
    if (!value.is_array() || value.size() != 3) {
        return false;
    }
    for (int axis = 0; axis < 3; ++axis) {
        if (!value[axis].is_number() || !(std::abs(value[axis].get<f32>()) < 32768)) {
            return false;
        }
        out[axis] = value[axis].get<f32>();
    }
    return true;
}

bool arrival(const Json& value, LFArrival& out) {
    Vec3 angles{};
    if (!fields(value, {"position", "yawRadians", "cameraPosition", "cameraRotationRadians"}) ||
        !coordinates(value["position"], out.position) || !value["yawRadians"].is_number() ||
        !coordinates(value["cameraPosition"], out.camera.position) ||
        !coordinates(value["cameraRotationRadians"], angles)) {
        return false;
    }
    out.yaw = value["yawRadians"].get<f32>();
    out.camera.pitch = angles.x;
    out.camera.yaw = angles.y;
    out.camera.roll = angles.z;
    return std::abs(out.yaw) < 32768;
}

bool requirements(const Json& value, LFRequirements& out) {
    if (!fields(value, {"runestones", "windowShards"}) || !indexValue(value["runestones"]) ||
        !indexValue(value["windowShards"])) {
        return false;
    }
    const auto runes = value["runestones"].get<u32>();
    const auto shards = value["windowShards"].get<u32>();
    if ((runes | shards) == 0 || ((runes & ~0x1fffU) != 0u) || ((shards & ~0x07feU) != 0u)) {
        return false;
    }
    out = {static_cast<u16>(runes), static_cast<u16>(shards)};
    return true;
}

bool music(const Json& value, LFStage& stage, const LFStockSnapshot& base) {
    if (!fields(value, {"baseIndex", "audioIndex"}) || !indexValue(value["baseIndex"]) ||
        !indexValue(value["audioIndex"])) {
        return false;
    }
    // Only catalog WADs already verified by digest can supply stream identifiers.
    const auto index = value["baseIndex"].get<u32>();
    const auto* source = base.catalog().file(index);
    WorldData data;
    if (!source || !source->path.starts_with("wdata/") || !source->path.ends_with(".wad") ||
        !data.load(base.path(index))) {
        return false;
    }
    const auto* row = data.audio(value["audioIndex"].get<s32>());
    if (!row || row->stream.empty()) {
        return false;
    }
    stage.music = *row;
    return true;
}

struct Bindings {
    const LFStockSnapshot& base;
    const LevelCatalog& stock;

    bool loading(const Json& value, LFStage& stage) const {
        if (stage.ref.isTower() || stage.ref.isSecret() || !fields(value, {"baseIndex", "levelIndex"}) ||
            !indexValue(value["baseIndex"]) || !indexValue(value["levelIndex"])) {
            return false;
        }
        const auto index = value["baseIndex"].get<u32>();
        const auto row = value["levelIndex"].get<usize>();
        const auto* source = base.catalog().file(index);
        WorldData data;
        if (!source || !source->path.starts_with("wdata/") || !source->path.ends_with(".wad") ||
            !data.load(base.path(index)) || row >= data.levels().size()) {
            return false;
        }
        const auto& level = data.levels()[row];
        stage.loadingFrom = stock.byName(level.name);
        stage.entryMovie = level.movie;
        return stage.loadingFrom && stage.loadingFrom->index == static_cast<s32>(row) &&
               static_cast<u32>(stage.loadingFrom->realmId) == data.realm();
    }

    bool usesRoutes = false;
    bool usesMedia = false;
    std::set<std::string> portalIds;
    usize lightsLeft = 16'384;

    bool read(const Json& data, LFStage& stage, Staging& files) {
        stage.ownItems = stage.native && data.contains("ownItems");
        const bool omit = data.contains("omitAnnouncement");
        const bool select = data.contains("music");
        const bool custom = data.contains("custom");
        const bool presentation = data.contains("loadingFrom");
        stage.omitMovie = data.contains("omitMovie");
        stage.omitMap = data.contains("omitMap");
        const usize count = 6U + static_cast<usize>(omit) + static_cast<usize>(select) +
                            static_cast<usize>(stage.ownItems) + static_cast<usize>(custom) +
                            static_cast<usize>(presentation) + static_cast<usize>(stage.omitMap) +
                            static_cast<usize>(stage.omitMovie);
        static constexpr std::array kRequired{"scene", "worldData", "itemBank",
                                             "authoredLights", "lightmaps", "exits"};
        if (!data.is_object() || data.size() != count ||
            !std::ranges::all_of(kRequired, [&](const auto* key) { return data.contains(key); }) ||
            (custom && (data["custom"] != true || !stage.ref.isTower() || !stage.native)) ||
            (omit && data["omitAnnouncement"] != true) ||
            (stage.omitMap && (!presentation || data["omitMap"] != true)) ||
            (stage.omitMovie && ((stage.added() && !presentation) || data["omitMovie"] != true)) ||
            (presentation && (!stage.native || !loading(data["loadingFrom"], stage))) ||
            (select && (!stage.native || !music(data["music"], stage, base))) ||
            !data["lightmaps"].is_null() || !data["exits"].is_array()) {
            return false;
        }
        stage.omitAnnouncement = omit;
        stage.customHub = custom;
        usesMedia |= omit || select || presentation || stage.omitMovie;
        const auto& info = data["worldData"];
        const auto& lights = data["authoredLights"];
        if (!fields(info, {"resourceId", "levelIndex"}) || !indexValue(info["levelIndex"]) ||
            !lights.is_array() || lights.size() > 4096 || lights.size() > lightsLeft) {
            return false;
        }
        lightsLeft -= lights.size();
        std::set<std::string> lightIds;
        for (const auto& record : lights) {
            if (!light(record, stage) || !lightIds.emplace(record["lightId"].get<std::string>()).second) {
                return false;
            }
        }
        stage.lights = lights;
        stage.worldIndex = info["levelIndex"].get<u32>();
        for (const auto& record : data["exits"]) {
            const bool named = record.contains("arrival");
            const bool original = record.contains("targetRouteTag");
            if (!record.is_object() || record.size() != 3U + static_cast<usize>(named) + static_cast<usize>(original) ||
                !record.contains("portalId") || !record.contains("itemIndex") ||
                !record.contains("targetLevelId") ||
                !identityField(record["portalId"]) || !indexValue(record["itemIndex"])) {
                return false;
            }
            const s32 index = record["itemIndex"].get<s32>();
            LFExit exit;
            if (named) {
                if (!arrival(record["arrival"], exit.arrival.emplace())) {
                    return false;
                }
                usesRoutes = true;
            }
            exit.portalId = record["portalId"].get<std::string>();
            if ((!stage.exits.empty() && index <= stage.exits.rbegin()->first) ||
                !portalIds.insert(exit.portalId).second) {
                return false;
            }
            const auto& target = record["targetLevelId"];
            if (original) {
                if (!stage.stockRoutes || !target.is_null() || !record["targetRouteTag"].is_string()) {
                    return false;
                }
                const auto tag = record["targetRouteTag"].get<std::string>();
                if (tag.size() != 2 || tag[0] < 'a' || tag[0] > 'z') {
                    return false;
                }
                const auto ref = stock.byTag(tag);
                if (!ref || ref->realmId < 1 || ref->realmId >= LevelRef::kTowerRealm ||
                    (named && ref->isSecret())) {
                    return false;
                }
                exit.stockRoute = true;
                exit.destination = *ref;
            } else if (!target.is_null()) {
                if (!identityField(target)) {
                    return false;
                }
                exit.targetLevelId = target.get<std::string>();
            } else if (stage.ref.isTower()) {
                return false;
            }
            stage.exits.emplace(index, std::move(exit));
        }
        stage.animated = data["scene"].is_object() && data["scene"].contains("anim") &&
                         !data["scene"]["anim"].is_null();
        // Every supported stage here consumes an exit figure from its explicit bank.
        return fs::create_directory(stage.root) &&
               bindArt(data["scene"], files, stage.root / "scene", true) &&
               bindArt(data["itemBank"], files, stage.root / "items", false) &&
               (!stage.ownItems || bindArt(data["ownItems"], files, stage.root / "own", false)) &&
               files.bind(info["resourceId"], Kind::WorldData, stage.root / "stage.wad");
    }
};

// Numeric handles are local to one open campaign. The manifest and save identities remain
// GUIDs. This marker lies outside all native records, including the secret and Tower worlds.
constexpr s32 kAddition = 14;

bool reachable(const std::vector<std::vector<usize>>& edges, usize expected) {
    std::vector<bool> seen(edges.size());
    std::vector<usize> queue{0};
    seen[0] = true;
    for (usize i = 0; i < queue.size(); ++i) {
        for (const auto next : edges[queue[i]]) {
            if (!seen[next]) {
                seen[next] = true;
                queue.push_back(next);
            }
        }
    }
    return queue.size() == expected;
}

bool connect(std::vector<LFStage>& stages, const std::map<std::string, usize>& additions) {
    // Node 0 is always the active hub. A virtual Tower keeps the same graph
    // when a stock-only package has no edited hub data.
    const bool hasHub = stages.front().ref.isTower();
    const usize offset = hasHub ? 0 : 1;
    const usize count = stages.size() + offset;
    const bool custom = hasHub && stages.front().customHub;
    LFStage tower;
    tower.ref = LevelRef::tower();
    const auto node = [&](usize index) -> const LFStage& {
        return index < offset ? tower : stages[index - offset];
    };
    std::map<std::string, usize> replacements;
    std::vector<std::vector<usize>> forward(count);
    std::vector<std::vector<usize>> reverse(count);
    for (usize i = 1; i < count; ++i) {
        const auto& stage = node(i);
        if (stage.added()) {
            continue;
        }
        replacements.emplace(stage.ref.name, i);
        if (!custom && stage.stockRoutes && !stage.ref.isSecret()) {
            // Native Tower access still controls when this route opens in play.
            forward.front().push_back(i);
        }
        if (stage.nativeReturn) {
            reverse.front().push_back(i);
        }
    }
    for (usize i = offset; i < count; ++i) {
        auto& from = stages[i - offset];
        for (auto& [item, exit] : from.exits) {
            usize target = 0;
            if (exit.stockRoute) {
                // A secret challenge resumes its parent without completing it.
                if (exit.destination.isSecret()) {
                    continue;
                }
                const auto it = replacements.find(exit.destination.name);
                if (it != replacements.end()) {
                    target = it->second;
                }
            } else {
                if (exit.targetLevelId) {
                    const auto it = additions.find(*exit.targetLevelId);
                    if (it == additions.end()) {
                        return false;
                    }
                    target = it->second + offset;
                }
                exit.destination = node(target).ref;
                exit.prerequisite = node(target).prerequisite;
                exit.requirements = node(target).requirements;
            }
            if (from.stockRoutes || from.added() || (i == 0u)) {
                forward[i].push_back(target);
            }
            if ((exit.prerequisite.empty() || exit.prerequisite == from.prerequisite) &&
                from.requirements.contains(exit.requirements)) {
                reverse[target].push_back(i);
            }
        }
    }
    if (!reachable(reverse, count)) {
        return false;
    }
    // Only an already possible departure can unlock a destination. Visiting the
    // producer alone cannot open its own way out.
    std::vector<std::vector<std::pair<usize, usize>>> waiting(count);
    std::vector<bool> seen(count);
    std::vector<bool> earned(count);
    std::vector<usize> visits{0};
    seen[0] = true;
    const auto visit = [&](usize id) {
        if (!seen[id]) {
            seen[id] = true;
            visits.push_back(id);
        }
    };
    std::vector<usize> rewards;
    // Visiting a target can append more work and reallocate visits.
    usize cursor = 0;
    while (cursor < visits.size()) {
        const auto index = visits[cursor++];
        for (const auto target : forward[index]) {
            const auto& required = node(target).prerequisite;
            if (!required.empty()) {
                const auto it = additions.find(required);
                if (it == additions.end() || !stages[it->second].trackCompletion) {
                    return false;
                }
                if (!earned[it->second + offset]) {
                    waiting[it->second + offset].emplace_back(index, target);
                    continue;
                }
            }
            visit(target);
            if (node(index).trackCompletion && !earned[index]) {
                earned[index] = true;
                rewards.push_back(index);
            }
        }
        while (!rewards.empty()) {
            const auto reward = rewards.back();
            rewards.pop_back();
            for (const auto& [source, target] : waiting[reward]) {
                visit(target);
                if (node(source).trackCompletion && !earned[source]) {
                    earned[source] = true;
                    rewards.push_back(source);
                }
            }
        }
    }
    return std::ranges::all_of(additions, [&](const auto& entry) {
        return seen[entry.second + offset];
    });
}
}

bool LFExit::open(std::span<const PartyMember> party) const {
    LFRequirements held;
    bool completed = prerequisite.empty();
    for (const auto& member : party) {
        if (member.fallen) {
            continue;
        }
        const auto& save = member.save;
        const auto& relics = save.progress().relics;
        held.runestones |= static_cast<u16>(relics.runes | relics.pendingRunes);
        held.windowShards |= static_cast<u16>(relics.shards | relics.pendingShards);
        completed |= std::ranges::binary_search(
            save.campaign.completed[static_cast<usize>(save.character)], prerequisite);
    }
    return completed && held.contains(requirements);
}

bool LFCampaign::complete(const LevelRef& from, const LevelRef& to,
                          std::span<PartyMember> party) const {
    const auto* left = stage(from);
    if (!left || !left->added() || !left->trackCompletion || to.isSecret() ||
        !std::ranges::any_of(left->exits, [&](const auto& entry) {
            return entry.second.destination == to && entry.second.open(party);
        })) {
        return false;
    }
    bool recorded = false;
    for (auto& member : party) {
        auto& save = member.save;
        if (member.fallen || save.campaign.key != key()) {
            continue;
        }
        auto& ids = save.campaign.completed[static_cast<usize>(save.character)];
        const auto at = std::ranges::lower_bound(ids, left->levelId);
        if (at == ids.end() || *at != left->levelId) {
            ids.insert(at, left->levelId);
            recorded = true;
        }
    }
    return recorded;
}

const LFExit* LFStage::exit(s32 instance) const {
    const auto found = exits.find(instance);
    return found == exits.end() ? nullptr : &found->second;
}

const LFStage* LFCampaign::stage(const LevelRef& ref) const {
    if (ref.realmId == kAddition) {
        if (ref.index < 0 || static_cast<usize>(ref.index) >= m_stages.size()) {
            return nullptr;
        }
        const auto& stage = m_stages[static_cast<usize>(ref.index)];
        return stage.ref == ref ? &stage : nullptr;
    }
    const auto found = m_stockStages.find(ref.name);
    if (found == m_stockStages.end()) {
        return nullptr;
    }
    const auto& stage = m_stages[found->second];
    return stage.ref == ref ? &stage : nullptr;
}

Result LFCampaign::openPair(const fs::path& file, std::string_view expectedDigest,
                            const LFStockSnapshot& base, const LevelCatalog& stock,
                            const fs::path& privateStaging, const fs::path& prepared, bool replay) {
    try {
        if (expectedDigest.size() != 64 || !fs::create_directory(privateStaging)) {
            return refuse("Missing independent package digest or fresh staging directory");
        }
        FileStream input(file);
        Staging resources(base, privateStaging);
        const auto pack = replay ? inspectLFPackage(input) : readLFPackage(input, &base, &resources);
        if (!pack) {
            return refuse("Package transport rejected at check " +
                          std::to_string(static_cast<int>(pack.error())));
        }
        if (pack->fileSha256 != expectedDigest) {
            return refuse("Package differs from the approved editor export");
        }
        if (replay && !resources.restore(*pack, prepared)) {
            return refuse("Prepared resource missing or changed");
        }
        const auto& metadata = pack->manifest;
        const auto& doc = pack->campaign;
        if (!metadata.supported() ||
            !fields(doc, {"schemaVersion", "campaignId", "hub", "realms", "levels"}) ||
            !indexValue(doc["schemaVersion"]) || doc["schemaVersion"] != 2 ||
            doc["campaignId"] != metadata.campaignId || !doc["realms"].is_array() ||
            !doc["levels"].is_array()) {
            return refuse("Expected a CORE-01 r2 Tower campaign");
        }
        const bool stockTower = metadata.native() && doc["hub"].is_null() &&
                                !doc["levels"].empty() &&
                                (doc["realms"].empty() || metadata.stockRoutes());
        if (!doc["hub"].is_object() && !stockTower) {
            return refuse("Expected a Tower or an explicit campaign hub");
        }
        std::map<std::string, usize> realms;
        for (const auto& realm : doc["realms"]) {
            if (!fields(realm, {"realmId", "displayName"}) || !identityField(realm["realmId"]) ||
                !label(realm["displayName"]) ||
                !realms.emplace(realm["realmId"].get<std::string>(), 0).second) {
                return refuse("Invalid or repeated realm");
            }
        }
        std::unique_ptr<LFCampaign> campaign(new LFCampaign);
        campaign->m_id = metadata.campaignId;
        campaign->m_packageId = metadata.packageId;
        auto& stages = campaign->m_stages;
        Bindings bindings{.base = base, .stock = stock, .portalIds = {}};
        bool gameplay = false;
        const bool hasHub = !doc["hub"].is_null();
        if (hasHub) {
            auto& hub = stages.emplace_back();
            hub.native = metadata.native();
            hub.stockRoutes = metadata.stockRoutes();
            hub.ref = LevelRef::tower();
            hub.root = privateStaging / "tower";
            if (stock.byTag("l1") != hub.ref || !bindings.read(doc["hub"], hub, resources)) {
                return refuse("Tower identity or resource binding failed");
            }
            campaign->m_stockStages.emplace(hub.ref.name, 0);
        }
        const bool customHub = hasHub && stages.front().customHub;
        if (customHub != metadata.hub()) {
            return refuse("Hub type does not match hub-01-r1");
        }
        std::set<std::string> ids;
        std::map<std::string, usize> additions;
        for (const auto& level : doc["levels"]) {
            const bool gated = level.contains("requirements");
            const bool shape = gated
                ? fields(level, {"levelId", "displayName", "mode", "realmId", "routeTag",
                                 "trackCompletion", "requiredCompletedLevelId", "data", "requirements"})
                : fields(level, {"levelId", "displayName", "mode", "realmId", "routeTag",
                                 "trackCompletion", "requiredCompletedLevelId", "data"});
            if (!shape || (gated && level["mode"] != "add") ||
                !identityField(level["levelId"]) || !label(level["displayName"]) ||
                !level["trackCompletion"].is_boolean() ||
                (!level["requiredCompletedLevelId"].is_null() &&
                 !identityField(level["requiredCompletedLevelId"]))) {
                return refuse("Invalid level or completion prerequisite");
            }
            const usize slot = stages.size();
            LFStage& stage = stages.emplace_back();
            stage.native = metadata.native();
            stage.stockRoutes = metadata.stockRoutes();
            stage.root = privateStaging / ("stage-" + std::to_string(slot));
            stage.levelId = level["levelId"].get<std::string>();
            if (!ids.insert(stage.levelId).second) {
                return refuse("Repeated level identity");
            }
            if (level["mode"] == "add" && level["routeTag"].is_null() &&
                identityField(level["realmId"])) {
                if (gated) {
                    if (!requirements(level["requirements"], stage.requirements)) {
                        return refuse("Invalid runestone or shard requirements");
                    }
                    bindings.usesRoutes = true;
                }
                stage.realmId = level["realmId"].get<std::string>();
                const auto realm = realms.find(stage.realmId);
                if (realm == realms.end()) {
                    return refuse("Undeclared realm");
                }
                ++realm->second;
                additions.emplace(stage.levelId, slot);
                if (!level["requiredCompletedLevelId"].is_null()) {
                    stage.prerequisite = level["requiredCompletedLevelId"].get<std::string>();
                }
                stage.trackCompletion = level["trackCompletion"].get<bool>();
                stage.ref.realmId = kAddition;
                stage.ref.index = static_cast<s32>(slot);
                stage.ref.name = "LF" + std::to_string(slot);
                stage.ref.title = level["displayName"].get<std::string>();
            } else if ((!customHub || stage.stockRoutes) && level["mode"] == "replace" &&
                       level["realmId"].is_null() &&
                       level["requiredCompletedLevelId"].is_null() &&
                       level["routeTag"].is_string() &&
                       !level["trackCompletion"].get<bool>()) {
                const auto tag = level["routeTag"].get<std::string>();
                if (tag.size() != 2 || tag[0] < 'a' || tag[0] > 'z' || tag == "l1" ||
                    (!stage.native && tag != "g1" && tag != "g2")) {
                    return refuse("Invalid stock route");
                }
                // A tag names a WAD row. Its scene can have a different number.
                const auto route = stock.byTag(tag);
                if (!route || route->index < 0 || route->realmId < 1 ||
                    route->realmId >= LevelRef::kTowerRealm ||
                    !campaign->m_stockStages.emplace(route->name, slot).second) {
                    return refuse("Missing or repeated stock route");
                }
                gameplay |= tag == "g2";
                stage.ref = *route;
            } else {
                return refuse("Unsupported level role");
            }
            const bool direct = (hasHub || stage.stockRoutes) && !stage.ref.isSecret();
            if (!bindings.read(level["data"], stage, resources) ||
                (!stage.added() && ((!direct && !stage.exits.empty()) ||
                                    stage.worldIndex != static_cast<u32>(stage.ref.index)))) {
                return refuse("Invalid scene, bank, lighting or exit binding for " + stage.levelId);
            }
            bindings.usesRoutes |= !stage.added() && !stage.exits.empty();
        }
        if (metadata.routes() != bindings.usesRoutes || metadata.media() != bindings.usesMedia) {
            return refuse("Campaign routes or media do not match required capabilities");
        }
        if ((hasHub && stages.front().worldIndex != 0) || !resources.complete() ||
            std::ranges::any_of(realms, [](const auto& entry) { return entry.second == 0; })) {
            return refuse("Unused resources, empty realm or unreachable route");
        }
        if (const auto error = qualifyLFStages(stages, base, privateStaging); !error.empty()) {
            return refuse(error);
        }
        for (auto& stage : stages) {
            if (const auto reason = checkLFStage(stage, base, gameplay)) {
                return refuse(stage.ref.name + " " + *reason);
            }
        }
        if (!connect(stages, additions)) {
            return refuse("Unused resources, empty realm or unreachable route");
        }
        if (!metadata.native() && gameplay != metadata.gameplay()) {
            return refuse("Campaign contents disagree with gameplay-01-r1");
        }
        if (!replay && !prepared.empty()) {
            resources.retain(prepared);
        }
        return campaign;
    } catch (const fs::filesystem_error&) {
        return refuse("Could not prepare the private resource tree");
    } catch (const FileError&) {
        return refuse("Could not read campaign or reference data");
    } catch (const FormatError&) {
        return refuse("Malformed native level data");
    }
}

}
