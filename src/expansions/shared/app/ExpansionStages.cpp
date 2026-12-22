#include "game/online/ExpansionStages.h"

#include <algorithm>
#include <array>
#include <exception>
#include <memory>
#include <utility>

#include "engine/core/Log.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/shared/app/LegendsCompletion.h"
#include "expansions/shared/app/LegendsConsoleWords.h"
#include "expansions/shared/app/LegendsStageMap.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsMapCatalog.h"
#include "expansions/shared/scenes/LegendsTraversal.h"
#include "game/level/LevelWorld.h"
#include "game/scenes/PlayScene.h"

namespace gdl::game {
namespace {
constexpr auto kN64 = std::to_array<std::string_view>(
    {"battle1", "battle2", "battle3", "boss1",   "boss2",   "castle1", "castle3",
     "castle4", "castle5", "castle6", "hell1",   "hell2",   "ice1",    "ice2",
     "ice3",    "ice4",    "ice5",    "mount1",  "mount2",  "mount3",  "mount4",
     "mount5",  "mount6",  "secret2", "secret3", "secret4", "secret5", "secret6",
     "tower2",  "town1",   "town2",   "town3",   "town4",   "town5"});
constexpr auto kDreamcast = std::to_array<std::string_view>(
    {"levela1", "levela2", "levela3", "levela4", "levela5", "levela6", "levelb1",
     "levelb2", "levelb3", "levelb4", "levelb5", "levelb6", "levelc1", "levelc2",
     "levelc3", "levelc4", "levelc5", "leveld1", "leveld2", "leveld3", "leveld4",
     "leveld5", "levele1", "levele2", "levelf1", "levelf2", "levelg1", "levelg4",
     "levelh1", "levelh2", "levelh3", "levelh4", "levelh5", "levelh6", "levels1",
     "levels2", "levels3", "levels4", "levels5", "levels6", "levelt1"});

constexpr std::array kPlatforms{LegendsPlatform::N64, LegendsPlatform::Dreamcast};
constexpr u32 kFirst = 0xfe00;

std::string_view tower(LegendsPlatform platform) {
    return platform == LegendsPlatform::N64 ? "tower2" : "levelt1";
}

LevelRef reference(LegendsPlatform platform, std::string_view name) {
    LevelRef level;
    level.realm = legendsPlatformName(platform);
    level.name = level.title = name;
    return level;
}
}

std::optional<formats::LegendsMap> readLegendsStage(const AssetLocator& files,
                                                    LegendsPlatform platform) {
    const bool n64 = platform == LegendsPlatform::N64;
    const auto world = files.find(n64 ? "worlds.wad" : "worlds.rom");
    const auto models = files.find(n64 ? "objects.wad" : "objects.rom");
    if (!world || !models) {
        return std::nullopt;
    }
    const auto worldBytes = readFile(*world);
    const auto modelBytes = readFile(*models);
    const auto placements = files.find("ipr.rom");
    const auto placementBytes = n64 && placements ? readFile(*placements) : std::vector<u8>{};
    auto map = n64 ? formats::LegendsMap::parseN64(worldBytes, modelBytes, placementBytes)
                   : formats::LegendsMap::parseDreamcast(worldBytes, modelBytes);
    if (n64) {
        const auto dynamic = files.find("texdyn.rom");
        const auto dynamicBytes = dynamic ? readFile(*dynamic) : std::vector<u8>{};
        for (auto& texture : formats::decodeLegendsN64Textures(modelBytes, dynamicBytes)) {
            map.textures.push_back({std::move(texture.image), texture.clampU, texture.clampV,
                                    texture.hasTransparency, std::move(texture.name),
                                    texture.external, texture.width, texture.height});
        }
    }
    if (!n64) {
        if (const auto pixels = files.find("textures.rom")) {
            map.textures = formats::decodeLegendsDreamcastTextures(modelBytes, readFile(*pixels));
        } else {
            map.warnings.emplace_back("textures.rom is missing; showing untextured geometry.");
        }
    }
    return map;
}

std::span<const std::string_view> ExpansionStages::maps(LegendsPlatform platform) {
    switch (platform) {
    case LegendsPlatform::N64: return kN64;
    case LegendsPlatform::Dreamcast: return kDreamcast;
    }
    return {};
}

void ExpansionStages::configure(u8 installed) {
    m_worlds = {{0, "legends.n64.gateway.label", (installed & 1) != 0},
                {1, "legends.dreamcast.gateway.label", (installed & 2) != 0}};
}

u8 ExpansionStages::mask(std::span<const GatewayWorld> worlds) {
    u8 result = 0;
    for (const auto& world : worlds) {
        if (world.usable && world.id < kPlatforms.size()) {
            result |= static_cast<u8>(1U << world.id);
        }
    }
    return result;
}

std::optional<LevelRef>
ExpansionStages::resolveMap(std::string_view name, std::optional<std::string_view> platform) const {
    const auto specified = platform ? legendsPlatformOf(*platform) : std::nullopt;
    if (platform && !specified) {
        return std::nullopt;
    }
    return resolve(name, specified, mask(m_worlds));
}

std::optional<LevelRef> ExpansionStages::resolve(std::string_view name,
                                                 std::optional<LegendsPlatform> platform,
                                                 u8 installed) {
    const auto canonical = LegendsProgress::mapIdentity(name);
    for (const auto world : kPlatforms) {
        if ((!platform || *platform == world) &&
            (installed & (1U << static_cast<u8>(world))) != 0 && canonical &&
            std::ranges::contains(maps(world), *canonical)) {
            return reference(world, *canonical);
        }
    }
    return std::nullopt;
}

std::optional<u32> ExpansionStages::sceneId(const LevelRef& stage) {
    for (const auto world : kPlatforms) {
        const auto names = maps(world);
        const auto found = std::ranges::find(names, stage.name);
        if (found != names.end() && stage == reference(world, *found)) {
            return kFirst + static_cast<u32>(world) * 256 +
                   static_cast<u32>(found - names.begin()) + 1;
        }
    }
    return std::nullopt;
}

std::optional<LevelRef> ExpansionStages::levelOf(u32 id) {
    if (id <= kFirst || id > 65535 || id % 256 == 0) {
        return std::nullopt;
    }
    const auto world = kPlatforms[(id - kFirst) / 256];
    const usize index = id % 256 - 1;
    if (index >= maps(world).size()) {
        return std::nullopt;
    }
    return reference(world, maps(world)[index]);
}

bool ExpansionStages::isTower(const LevelRef& level) {
    return std::ranges::any_of(kPlatforms,
                               [&](auto world) { return level == reference(world, tower(world)); });
}

bool ExpansionStages::parksParent(const LevelRef& level) {
    return level.name.starts_with("levels") &&
           level.realm == legendsPlatformName(LegendsPlatform::Dreamcast) && sceneId(level);
}

bool ExpansionStages::resumeParent(PlayScene& scene, std::span<const PartyMember> members) {
    const auto* native =
        scene.world() ? dynamic_cast<const LegendsLevel*>(scene.world()->imported()) : nullptr;
    if (!native || !native->entersCoinRoom()) {
        return false;
    }
    const auto entry = native->secretEntry();
    if (!entry || !scene.recoverImportedDeparture()) {
        return false;
    }
    scene.returnFromImportedChallenge(
        members, {.position = entry->position, .leader = entry->player, .yaw = entry->yaw});
    return true;
}

std::optional<LevelRef> ExpansionStages::destination(const PlayScene& scene, u8 installed) {
    if (const auto gateway = scene.gatewayDeparture()) {
        if (!gateway->world) {
            return LevelRef::tower();
        }
        if (*gateway->world >= kPlatforms.size()) {
            return std::nullopt;
        }
        const auto world = kPlatforms[*gateway->world];
        return resolve(tower(world), world, installed);
    }
    const auto* native = dynamic_cast<const LegendsLevel*>(scene.world()->imported());
    if (native && !scene.consoleTravelRequest()) {
        const auto world = native->platform();
        return resolve(native->destination().value_or(std::string(tower(world))), world, installed);
    }
    const auto& target = scene.destination();
    if (target.realmId == -1) {
        const auto matched = resolve(target.name, std::nullopt, installed);
        return matched == target ? matched : std::nullopt;
    }
    return target;
}

bool ExpansionStages::complete(const PlayScene& scene, std::vector<PartyMember>& party) {
    if (auto completed = completedLegendsTravel(scene)) {
        party = std::move(completed->party);
        return true;
    }
    const auto* native = dynamic_cast<const LegendsLevel*>(scene.world()->imported());
    if (native && native->destination()) {
        native->completeTravel(party);
    }
    return false;
}

bool ExpansionStages::Arrival::validFor(u32 stage) const {
    if (from == 0) {
        return *this == Arrival{};
    }
    const auto source = levelOf(from);
    const auto target = levelOf(stage);
    if (source && target && parksParent(*target)) {
        return source->realm == target->realm && !isTower(*source) && !parksParent(*source) &&
               !ending && obelisks == 0 && runestones == 0 && shards == 0;
    }
    return source && target && source->realm == target->realm && !isTower(*source) &&
           isTower(*target) && (!ending || source->name == "hell2");
}

ExpansionStages::Arrival ExpansionStages::arrival(const PlayScene& scene,
                                                  std::span<const PartyMember> before) {
    Arrival visit;
    const auto* native = dynamic_cast<const LegendsLevel*>(scene.world()->imported());
    if (!native || !native->destination() || native->isTower()) {
        return visit;
    }
    visit.from = sceneId(scene.world()->ref()).value_or(0);
    if (native->entersCoinRoom()) {
        return native->platform() == LegendsPlatform::Dreamcast ? visit : Arrival{};
    }
    visit.ending = native->endsCampaign();
    for (const auto& member : before) {
        if (!member.fallen) {
            const auto& pieces = member.save.progress().legendsProgress(native->platform());
            visit.runestones |= pieces.runestones;
            visit.shards |= pieces.shards;
            visit.obelisks |= pieces.obelisks;
        }
    }
    return visit;
}

bool ExpansionStages::load(RenderDevice& device, const std::filesystem::path& root,
                           const LevelRef& stage, std::span<const PartyMember> party,
                           LevelWorld& world, PlayOptions& options, const Arrival& visit) {
    const auto platform = legendsPlatformOf(stage.realm);
    const auto selected =
        std::ranges::find_if(party, [](const PartyMember& m) { return !m.fallen; });
    if (selected == party.end() || !platform ||
        resolve(stage.name, platform, mask(m_worlds)) != stage ||
        !visit.validFor(sceneId(stage).value_or(0))) {
        return false;
    }
    try {
        const auto catalog = legendsMaps(*platform, root, paths::executableDirectory(),
                                         std::filesystem::current_path());
        const auto path = legendsMapPath(catalog, stage.name);
        if (!path) {
            return false;
        }
        const AssetLocator files{*path};
        auto map = readLegendsStage(files, *platform);
        if (!map) {
            return false;
        }
        auto adapter = LegendsSceneAdapter::load(device, *platform, files.root(), *map,
                                                 static_cast<s32>(party.size()));
        auto native =
            std::make_shared<LegendsLevel>(device, *map, std::move(adapter), files.root(), root);
        native->setOnlineSimulation(true);
        native->initializeParty(party);
        ClassDataSet classes;
        classes.load(root / "pdata");
        LegendsTraversal entrance;
        std::optional<formats::LegendsMapStart> startPoint;
        if (parksParent(stage)) {
            const auto source = levelOf(visit.from);
            native->returnTo(source ? source->name : std::string(tower(*platform)));
        } else if (const auto left = levelOf(visit.from)) {
            bool queued = false;
            if (*platform == LegendsPlatform::N64) {
                auto before = *selected;
                auto& pieces = before.save.progress().legendsProgress(*platform);
                pieces.runestones = visit.runestones;
                pieces.shards = visit.shards;
                pieces.obelisks = visit.obelisks;
                queued = native->announceProgress(std::span{&before, 1}, party, visit.ending);
            }
            startPoint = native->towerArrival(map->starts, left->name, party, queued);
        }
        entrance.open(*map, selected->player, selected->save,
                      classes.stats(selected->save.character), startPoint);
        Vec3 low = entrance.start();
        Vec3 high = low;
        for (const auto& face : map->collision) {
            for (const auto& vertex : face.vertices) {
                low = glm::min(low, vertex);
                high = glm::max(high, vertex);
            }
        }
        WorldLocator start;
        start.kind = LocatorKind::Start;
        start.position = entrance.start();
        start.rotation.y = entrance.actor().yaw() - kPi;
        options.position = options.position.value_or(entrance.start());
        options.yaw = options.yaw.value_or(entrance.actor().yaw());
        options.welcome = false;
        options.arriving = false;
        return world.loadImported(device, root, stage,
                                  WorldLayout::fromDecoded({}, {start}, low, high),
                                  entrance.collision(), std::move(native));
    } catch (const std::exception& error) {
        log::error("Online expansion stage {}: {}", stage.name, error.what());
        return false;
    }
}
}
