#include <algorithm>
#include <exception>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/core/Assert.h"
#include "engine/core/Log.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/dreamcast/scenes/LegendsDreamcastMovies.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/n64/level/LegendsAdvice.h"
#include "expansions/n64/level/LegendsUnlocks.h"
#include "expansions/n64/scenes/LegendsN64Music.h"
#include "expansions/shared/app/LegendsCompletion.h"
#include "expansions/shared/app/LegendsConsoleWords.h"
#include "expansions/shared/app/LegendsGateways.h"
#include "expansions/shared/app/LegendsTravel.h"
#include "expansions/shared/characters/LegendsVisit.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/scenes/LegendsLevel.h"
#include "expansions/shared/scenes/LegendsMapCatalog.h"
#include "game/app/Gauntlet.h"
#include "game/app/Scenario.h"
#include "game/console/ConsoleHost.h"
#include "game/console/ConsoleListings.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/tower/TowerGateways.h"

namespace gdl::game {
const std::vector<LegendsMapEntry>& Gauntlet::foundLegendsMaps(LegendsPlatform platform,
                                                               bool rescan) const {
    auto& found = m_legendsMaps[platform == LegendsPlatform::N64 ? 0 : 1];
    if (rescan || !found.has_value()) {
        found = legendsMaps(platform, m_options.unpackedDirectory, paths::executableDirectory(),
                            std::filesystem::current_path());
    }
    return *found;
}

std::span<const GatewayWorld> Gauntlet::GatewayRouting::worlds() {
    // Searched from where the console's maps are, so both find the same extraction.
    std::error_code error;
    const auto working = std::filesystem::current_path(error); // none when it cannot be read
    m_worlds = legendsGatewayWorlds(m_game.m_options.unpackedDirectory,
                                    paths::executableDirectory(), working);
    greyUnopened(m_worlds, m_unopened);
    return m_worlds;
}

bool Gauntlet::GatewayRouting::depart(const GatewayDestination& destination) {
    if (!destination.world) {
        return m_game.openGatewayHome();
    }
    if (m_game.openGatewayWorld(*destination.world)) {
        return true;
    }
    if (std::ranges::find(m_unopened, *destination.world) == m_unopened.end()) {
        m_unopened.push_back(*destination.world);
    }
    return false;
}

bool Gauntlet::openScenarioVisit(const ScenarioVisit& visit) {
    const auto found = findLegendsMap(visit.map, std::nullopt);
    if (!found) {
        log::error("Scenario: no installed Legends map is named {}", visit.map);
        return false;
    }
    auto party = m_play->scene.party();
    for (PartyMember& member : party) {
        LegendsProgress& progress = member.save.progress().legendsProgress(found->first);
        for (const s32 obelisk : visit.obelisks) {
            progress.add(LegendsRelic::Obelisk, obelisk);
        }
        for (const s32 shard : visit.shards) {
            progress.add(LegendsRelic::Shard, shard);
        }
        for (const s32 runestone : visit.runestones) {
            progress.add(LegendsRelic::Runestone, runestone);
        }
    }
    LegendsOpening opening{.platform = found->first,
                           .directory = found->second,
                           .party = std::move(party),
                           .left = visit.from.empty() ? std::nullopt : std::optional{visit.from},
                           .ending = visit.ending};
    // The Dreamcast's ending is its two movies, played before its Tower opens again.
    MovieQueue movies;
    if (visit.ending && found->first == LegendsPlatform::Dreamcast) {
        for (MovieSource& movie :
             legendsDreamcastEndingMovies(found->second.parent_path().parent_path())) {
            movies.add(std::move(movie));
        }
    }
    if (movies.empty()) {
        return openLegendsMap(m_console, std::move(opening));
    }
    playMovies(std::move(movies), [this, opening = std::move(opening)] {
        if (!openLegendsMap(m_console, opening)) {
            log::error("Scenario: the Legends map did not open after its ending's movies");
        }
    });
    return true;
}

bool Gauntlet::openGatewayWorld(u8 world) {
    std::error_code error;
    const auto working = std::filesystem::current_path(error);
    auto tower = legendsGatewayTower(world, m_options.unpackedDirectory,
                                     paths::executableDirectory(), working);
    if (!tower) {
        log::warn("Sumner's gateway: world {} has no tower this installation can open; the "
                  "party stays where it stood",
                  world);
        return false;
    }
    return openLegendsMap(m_console, {.platform = tower->platform,
                                      .directory = std::move(tower->directory),
                                      .arrival = LegendsArrival::Gateway,
                                      .party = m_play->scene.party()});
}

bool Gauntlet::openGatewayHome() {
    // Dark Legacy's Tower opens afresh for the party as it stands, the way a level's journey
    // opens it, beside the world it leaves; that world stays should the Tower not open.
    auto party = m_play->scene.party();
    PlayOptions options = gatewayHomeArrival();
    options.partyCount = m_partyCountOverride;
    options.consoleCheats = m_consoleCheats;
    auto next = std::make_unique<PlaySession>();
    m_play->scene.suspendForImportedLevel();
    if (!next->scene.open(renderDevice(), services(), next->world, party, options, playLinks())) {
        m_play->scene.resumeAfterImportedLevel();
        log::warn("Sumner's gateway home: Dark Legacy's Tower did not open; the party stays where "
                  "it stood");
        return false;
    }
    // A save boundary, as every Legends map opened for a party is, once the Tower stands open.
    autoSave(party);
    for (const auto& member : party) {
        next->scene.setSaveSlot(member.player, member.slot);
    }
    renderDevice().waitIdle();
    // The visit is over: its music, its books and any level the console parked for it go.
    if (m_legendsSounds) {
        m_legendsSounds->stopAll();
        m_legendsSounds.reset();
    }
    m_legendsOrigin.reset();
    m_legendsEntryParty.clear();
    m_legendsTowerParty.clear();
    m_play = std::move(next);
    m_play->scene.releaseSounds();
    m_sounds->setCategoryScale(SoundCategory::Music, m_musicDuck.level());
    m_sounds->setCategoryScale(SoundCategory::Effects, 1);
    setMaxFrameRate(m_config.timing.gameplayFrameRate);
    window().stopRumble();
    resetPlayInput();
    log::info("Through Sumner's gateway home to Dark Legacy's Tower");
    return true;
}

bool Gauntlet::legendsMapsInstalled(bool rescan) const {
    bool installed = false;
    for (const LegendsPlatform platform : {LegendsPlatform::N64, LegendsPlatform::Dreamcast}) {
        const bool any = !foundLegendsMaps(platform, rescan).empty();
        installed = installed || any;
    }
    return installed;
}

std::optional<std::span<const std::string_view>> Gauntlet::legendsConsoleHold() const {
    if (!m_legendsPreview.isOpen()) {
        return std::nullopt;
    }
    return kLegendsPreviewWords;
}

void Gauntlet::registerLegendsConsole(ConsoleHost& host, ConsoleListings& listings) {
    registerLegendsConsoleWords(
        host, listings,
        {.visiting =
             [this] {
                 return m_legendsPreview.isOpen() || m_legendsOrigin != nullptr ||
                        !m_legendsEntryParty.empty();
             },
         .installed = [this](bool rescan) { return legendsMapsInstalled(rescan); },
         .mapNames =
             [this](LegendsPlatform platform) {
                 std::vector<std::string> names;
                 for (const LegendsMapEntry& map : foundLegendsMaps(platform, false)) {
                     names.push_back(map.name);
                 }
                 return names;
             },
         .find =
             [this](std::string_view name, std::optional<LegendsPlatform> platform) {
                 return findLegendsMap(name, platform);
             },
         .open =
             [this](DevConsole& console, LegendsPlatform platform,
                    const std::filesystem::path& directory, bool walk) {
                 openLegendsMap(console,
                                {.platform = platform, .directory = directory, .playable = walk});
             },
         .close = [this](DevConsole& console) { consoleLegendsClose(console); },
         .walkingNative =
             [this] {
                 return m_online == nullptr &&
                        dynamic_cast<const LegendsLevel*>(m_play->world.imported()) != nullptr;
             },
         .unlockTower = [this](DevConsole& console) { consoleLegendsUnlockTower(console); }});
}

void Gauntlet::consoleLegendsUnlockTower(DevConsole& console) {
    auto* native = dynamic_cast<LegendsLevel*>(m_play->world.imported());
    GDL_VERIFY(native != nullptr, "unlock_tower's native form runs in a native world alone");
    if (native->platform() != LegendsPlatform::N64) {
        console.print("Native Dreamcast tower unlocking is not supported yet.");
        return;
    }
    try {
        const auto root = native->directory().parent_path().parent_path();
        const auto program = AssetLocator{root}.find("_program/game.bin");
        if (!program) {
            console.print("The native N64 unlock table is unavailable.");
            return;
        }
        const auto unlocks = LegendsN64Unlocks::decode(readFile(*program));
        s32 changed = 0;
        for (s32 player = 0; player < PlayScene::kPlayerCount; ++player) {
            if (const auto* current = m_play->scene.liveSave(player)) {
                auto save = *current;
                const bool unlocked =
                    unlocks.unlockAll(save.progress().legendsProgress(LegendsPlatform::N64));
                m_play->scene.replaceSave(player, std::move(save));
                if (unlocked) {
                    ++changed;
                }
            }
        }
        // Native gates observe the live union on the next gameplay tick.
        // Never reopen the Dark Legacy tower or mutate its crystal/relic bits.
        console.print(std::format("The N64 tower stands open to {} character{}.", changed,
                                  changed == 1 ? "" : "s"));
    } catch (const std::exception& error) {
        console.print(std::format("Native tower unlock failed: {}", error.what()));
    }
}

std::optional<std::pair<LegendsPlatform, std::filesystem::path>>
Gauntlet::findLegendsMap(std::string_view name, std::optional<LegendsPlatform> platform) const {
    for (const LegendsPlatform candidate : {LegendsPlatform::N64, LegendsPlatform::Dreamcast}) {
        if (platform.has_value() && *platform != candidate) {
            continue;
        }
        if (const auto directory = legendsMapPath(foundLegendsMaps(candidate, true), name)) {
            return std::pair{candidate, *directory};
        }
    }
    return std::nullopt;
}

void Gauntlet::consoleLegendsClose(DevConsole& console) {
    if (m_play->scene.leaving()) {
        console.print("Wait for the current level transition to finish.");
        return;
    }
    if (!m_legendsPreview.isOpen() && m_legendsOrigin) {
        if (closeLegendsLevel()) {
            console.print("Returned from the Legends level.");
        }
        return;
    }
    // A visit begun at Sumner's gateway parks nothing: goto back takes the party home as his
    // gateway does.
    if (!m_legendsPreview.isOpen() && !m_legendsEntryParty.empty() && m_play->world.imported()) {
        if (openGatewayHome()) {
            console.print("Returned from the Legends level.");
        }
        return;
    }
    if (!m_legendsPreview.isOpen()) {
        console.print("Not in a Legends map.");
        return;
    }
    // Direct render backends do not retain texture leases for queued frames.
    renderDevice().waitIdle();
    commitLegendsProgress();
    m_legendsPreview.close();
    if (m_legendsSounds) {
        m_legendsSounds->stopAll();
        m_legendsSounds.reset();
    }
    m_play->scene.releaseSounds();
    if (const auto* native = dynamic_cast<const LegendsLevel*>(m_play->world.imported())) {
        startLegendsMusic(native->directory(), native->platform(), console);
    }
    window().holdCursor(false);
    resetPlayInput();
    console.print("Returned from the Legends map preview.");
}

bool Gauntlet::openLegendsMap(DevConsole& console, LegendsOpening opening) {
    const bool n64 = opening.platform == LegendsPlatform::N64;
    const bool gateway = opening.arrival == LegendsArrival::Gateway;
    // Nobody reads the console on a journey through Sumner's gateway: the log says what failed.
    const auto refuse = [&](std::string_view message) {
        console.print(message);
        if (gateway) {
            log::warn("Sumner's gateway to {}: {}", paths::utf8(opening.directory), message);
        }
        return false;
    };
    const auto* imported = m_play->world.imported();
    const auto nativeDeparture = imported ? imported->departure() : std::nullopt;
    // Only the Legends world's own departure and the departure through Sumner's gateway open a
    // map from a scene that is leaving, once they cover the view: a console command never
    // bypasses the exit animation.
    const bool internalTravel = opening.arrival == LegendsArrival::Departure;
    if (internalTravel &&
        !(imported != nullptr && imported->travelRequested() && m_play->scene.leaving() &&
          (nativeDeparture
               ? nativeDeparture->covered(m_play->scene.travel().transition().covering())
               : m_play->scene.travel().transition().covering() &&
                     m_play->scene.travel().departure().finished()))) {
        return refuse("The native departure has not finished.");
    }
    if (gateway &&
        !(m_play->scene.gatewayDeparture() && m_play->scene.travel().transition().covering())) {
        return refuse("The departure through the gateway has not finished.");
    }
    const PlaySession* const left = m_play.get();
    bool suspended = false;
    try {
        if (!m_play->scene.isOpen() || (m_play->scene.leaving() && !internalTravel && !gateway) ||
            m_journey.has_value()) {
            return refuse("Enter an offline level before opening a Legends map.");
        }
        const AssetLocator files{opening.directory};
        const auto world = files.find(n64 ? "worlds.wad" : "worlds.rom");
        const auto models = files.find(n64 ? "objects.wad" : "objects.rom");
        if (!world || !models) {
            return refuse("The directory must contain the native worlds and objects files.");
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
                map.textures =
                    formats::decodeLegendsDreamcastTextures(modelBytes, readFile(*pixels));
            } else {
                map.warnings.emplace_back("textures.rom is missing; showing untextured geometry.");
            }
        }
        auto adapter = LegendsSceneAdapter::load(
            renderDevice(), opening.platform, files.root(), map,
            opening.playable ? static_cast<s32>(opening.party ? opening.party->size()
                                                              : m_play->scene.party().size())
                             : 1);
        console.print(std::format("Native presentation: {} fixtures, {} world texture animations.",
                                  adapter->fixtureCount(), adapter->textureAnimationCount()));
        console.print(std::format("{} placed pickups have verified gameplay mappings.",
                                  adapter->pickups().size()));
        for (const auto& warning : adapter->warnings()) {
            console.print(warning);
        }
        if (m_legendsPreview.isOpen()) {
            renderDevice().waitIdle();
            if (!commitLegendsProgress()) {
                return false;
            }
        }
        // The N64 Tower plays its ending for a party come straight from its last victory.
        bool ending = false;
        if (opening.playable) {
            auto party = opening.party ? std::move(*opening.party) : m_play->scene.party();
            if (internalTravel && !opening.completionRecorded) {
                if (const auto* previous = dynamic_cast<const LegendsLevel*>(imported)) {
                    previous->completeTravel(party);
                }
            }
            const auto selected = std::ranges::find_if(
                party, [](const PartyMember& member) { return !member.fallen; });
            if (selected == party.end()) {
                return refuse("Select a character before exploring a Legends map.");
            }
            ClassDataSet classes;
            classes.load(m_options.unpackedDirectory / "pdata");
            // A tower stands a party come back from a stage where the native tower does: in
            // that stage's wing while it is open to the party, else at its own entrance.
            std::optional<formats::LegendsMapStart> arrival;
            if (adapter->isTower()) {
                const auto* departed = dynamic_cast<const LegendsLevel*>(imported);
                const std::optional<std::string> left =
                    opening.left ? opening.left
                    : departed != nullptr && departed->platform() == opening.platform
                        ? std::optional{paths::utf8(departed->directory().filename())}
                        : std::nullopt;
                if (left) {
                    LegendsProgress held;
                    for (const PartyMember& member : party) {
                        if (member.fallen) {
                            continue;
                        }
                        const LegendsProgress& own =
                            member.save.progress().legendsProgress(opening.platform);
                        held.obelisks |= own.obelisks;
                        held.shards |= own.shards;
                    }
                    const auto sections = adapter->towerSections(map.starts);
                    const usize section = adapter->towerSection(*left, held);
                    if (section > 0 && section < sections.size()) {
                        arrival = sections[section].entrance;
                    }
                }
            }
            LegendsTraversal entrance;
            entrance.open(map, selected->player, selected->save,
                          classes.stats(selected->save.character), arrival);
            Vec3 low = entrance.start();
            Vec3 high = low;
            for (const auto& face : map.collision) {
                for (const auto& vertex : face.vertices) {
                    low = glm::min(low, vertex);
                    high = glm::max(high, vertex);
                }
            }
            WorldLocator start;
            start.kind = LocatorKind::Start;
            start.position = entrance.start();
            start.rotation.y = entrance.actor().yaw() - kPi;
            if (n64 && !m_legendsAdvice) {
                m_legendsAdvice = std::make_shared<LegendsAdviceState>();
            }
            auto native = std::make_shared<LegendsLevel>(renderDevice(), map, std::move(adapter),
                                                         files.root(), m_options.unpackedDirectory,
                                                         n64 ? m_legendsAdvice : nullptr);
            native->initializeParty(party);
            if (opening.entrySpoken) {
                native->entrySpoken();
            }
            // Within a visit the N64 Tower shows what the party has brought it since its last stay
            // there; a first visit queues nothing, as the native Tower opens straight into play.
            const bool visiting = !m_legendsEntryParty.empty();
            const auto* const won = dynamic_cast<const LegendsLevel*>(imported);
            ending = n64 && native->adapter().isTower() &&
                     (opening.ending || (won != nullptr && won->endsCampaign()));
            if (n64 && native->adapter().isTower() && (visiting || ending)) {
                const std::vector<PartyMember>& seen = !visiting ? party
                                                       : m_legendsTowerParty.empty()
                                                           ? m_legendsEntryParty
                                                           : m_legendsTowerParty;
                native->announceProgress(seen, party, ending);
            }
            auto next = std::make_unique<PlaySession>();
            LevelRef ref;
            ref.realmId = -1; // native realm IDs must never index the GDL campaign
            ref.realm = std::string(legendsPlatformName(opening.platform));
            ref.name = paths::utf8(native->directory().filename());
            ref.title = ref.name;
            ref.directory = paths::utf8(files.root());
            if (!next->world.loadImported(renderDevice(), m_options.unpackedDirectory, ref,
                                          WorldLayout::fromDecoded({}, {start}, low, high),
                                          entrance.collision(), native)) {
                return refuse("The native map could not be bound to gameplay.");
            }
            PlayOptions options;
            options.position = entrance.start();
            options.yaw = entrance.actor().yaw();
            options.welcome = false;
            options.partyCount = m_partyCountOverride;
            options.consoleCheats = m_consoleCheats;
            // Keep an admitted exit phrase alive until the successfully opened
            // destination takes ownership. A console jump still stops it.
            m_play->scene.suspendForImportedLevel(internalTravel);
            suspended = true;
            if (!next->scene.open(renderDevice(), services(), next->world, party, options,
                                  playLinks())) {
                m_play->scene.resumeAfterImportedLevel();
                return refuse("The native map's shared gameplay resources could not be loaded.");
            }
            // Every way a party comes to a native map but the console's is a save boundary.
            // Prepare/open the destination first so a missing or malformed destination cannot
            // manufacture completion on disk. Preserve assigned save slots in the new live
            // party, not only in this temporary snapshot.
            if (opening.arrival != LegendsArrival::Console) {
                autoSave(party);
                for (const auto& member : party) {
                    next->scene.setSaveSlot(member.player, member.slot);
                }
            }
            renderDevice().waitIdle();
            if (internalTravel) {
                if (auto* previous = dynamic_cast<LegendsLevel*>(m_play->world.imported())) {
                    native->continueSpeechFrom(*previous);
                }
            }
            m_legendsPreview.close();
            // The visit starts with the first map opened for it. Only the console's goto parks
            // the campaign level it leaves, for goto back; any other scene left goes.
            const LegendsVisitStep step = legendsVisitStep(opening.arrival, visiting);
            if (step.starts) {
                m_legendsEntryParty = party;
                m_legendsTowerParty = party;
            }
            if (step.parks) {
                m_legendsOrigin = std::move(m_play);
            }
            if (n64 && native->adapter().isTower()) {
                m_legendsTowerParty = party;
            }
            m_play = std::move(next);
            m_play->scene.releaseSounds();
            m_sounds->setCategoryScale(SoundCategory::Music, m_musicDuck.level());
            m_sounds->setCategoryScale(SoundCategory::Effects, 1);
            setMaxFrameRate(m_config.timing.gameplayFrameRate);
        } else {
            m_legendsPreview.open(renderDevice(), map, std::move(adapter));
            m_play->scene.holdSounds();
        }
        // That ending has a song of its own in place of the Tower's (game.bin e0044a18).
        startLegendsMusic(files.root(), opening.platform, console,
                          ending ? std::optional{kLegendsN64EndingSong} : std::nullopt);
        window().stopRumble();
        resetPlayInput();
        console.print(std::format("Legends native map: {} objects.", map.objects.size()));
        if (opening.playable) {
            console.print("Normal party controls, combat, inventory and pause are active.");
            console.print(
                "Escape opens the pause menu. Save normally after returning to keep rewards.");
        } else {
            console.print("Native scene preview. goto <map> without preview walks its collision.");
            console.print(std::string{FreeCamera::kHelp});
        }
        console.print("goto back returns to the level left for it.");
        for (const auto& warning : map.warnings) {
            console.print(warning);
        }
        return true;
    } catch (const std::exception& error) {
        // A scene that stood aside for a map that did not open is taken up again.
        const bool opened = opening.playable ? m_play.get() != left : m_legendsPreview.isOpen();
        if (!opened && suspended && m_play->scene.isOpen()) {
            m_play->scene.resumeAfterImportedLevel();
        }
        const std::string message = std::format("Legends map was not opened: {}", error.what());
        if (opened) {
            console.print(message);
            return true;
        }
        return refuse(message);
    }
}

void Gauntlet::updateLegendsPreview(f64 deltaSeconds) {
    const bool wasOpen = m_console.open();
    m_console.setSession(consoleSession());
    m_console.update(deltaSeconds, input(), m_config.menu.console);
    const bool captures = m_console.open() || wasOpen;
    if (m_legendsPreview.isOpen() && !captures && input().wasKeyPressed(Key::Escape)) {
        renderDevice().waitIdle();
        commitLegendsProgress();
        m_legendsPreview.close();
        if (m_legendsSounds) {
            m_legendsSounds->stopAll();
            m_legendsSounds.reset();
        }
        m_play->scene.releaseSounds();
        if (const auto* native = dynamic_cast<const LegendsLevel*>(m_play->world.imported())) {
            startLegendsMusic(native->directory(), native->platform(), m_console);
        }
        resetPlayInput();
    }
    if (m_legendsPreview.playable()) {
        m_legendsPreview.updatePlayable(input(), static_cast<f32>(deltaSeconds), captures,
                                        m_config);
    } else {
        m_legendsPreview.update(input(), static_cast<f32>(deltaSeconds), captures);
    }
    window().holdCursor(m_legendsPreview.isOpen() && !m_legendsPreview.playable() && !captures &&
                        input().isKeyDown(Key::MouseRight));
    m_sounds->setCategoryScale(SoundCategory::Music,
                               m_legendsPreview.isOpen() ? 0.0f : m_musicDuck.level());
    m_sounds->setCategoryScale(SoundCategory::Effects, m_legendsPreview.isOpen() ? 0.0f : 1.0f);
    m_sounds->update();
    if (m_legendsSounds) {
        m_legendsSounds->update();
    }
}

bool Gauntlet::commitLegendsProgress() {
    if (m_legendsOrigin) {
        const auto visiting = m_play->scene.party();
        std::vector<std::pair<s32, CharacterSave>> changes;
        for (const auto& before : m_legendsEntryParty) {
            if (before.fallen) {
                continue; // that seat waited outside the visit and earned no rewards
            }
            const auto after = std::ranges::find_if(visiting, [&](const PartyMember& member) {
                return member.player == before.player;
            });
            const auto* live = m_legendsOrigin->scene.liveSave(before.player);
            if (!live) {
                m_console.print("The native visit could not be returned to its original party.");
                return false;
            }
            // A fallen player can leave the local session. That does not prevent
            // the remaining party returning; no rewards are copied for that seat.
            if (after == visiting.end()) {
                continue;
            }
            auto candidate = *live;
            if (!commitLegendsVisit(candidate, before.save, after->save)) {
                m_console.print("The original character changed; its newer state was preserved.");
                return false;
            }
            changes.emplace_back(before.player, std::move(candidate));
        }
        for (auto& [player, save] : changes) {
            m_legendsOrigin->scene.replaceSave(player, std::move(save));
            const auto returned = std::ranges::find(visiting, player, &PartyMember::player);
            m_legendsOrigin->scene.setSaveSlot(player, returned->slot);
            m_legendsOrigin->scene.restat(player);
        }
        m_legendsEntryParty = m_legendsOrigin->scene.party();
        return true;
    }
    const auto* traversal = m_legendsPreview.traversal();
    if (!traversal) {
        return true;
    }
    const s32 player = traversal->actor().player();
    const auto* live = m_play->scene.liveSave(player);
    auto updated = live ? *live : CharacterSave{};
    if (!live || !m_legendsPreview.transferProgress(updated)) {
        m_console.print("Legends rewards were not applied: the parked character changed during "
                        "this visit. Its newer state was preserved.");
        return false;
    }
    m_play->scene.replaceSave(player, std::move(updated));
    m_play->scene.restat(player);
    return true;
}

bool Gauntlet::closeLegendsLevel(bool keepProgress) {
    if (!m_legendsOrigin || (keepProgress && !commitLegendsProgress())) {
        return false;
    }
    renderDevice().waitIdle();
    m_play = std::move(m_legendsOrigin);
    m_legendsEntryParty.clear();
    m_legendsTowerParty.clear();
    if (m_legendsSounds) {
        m_legendsSounds->stopAll();
        m_legendsSounds.reset();
    }
    m_play->scene.resumeAfterImportedLevel();
    // The level left for the map held the cheats it had then; the visit's go on.
    for (s32 seat = 0; seat < PlayScene::kPlayerCount; ++seat) {
        m_play->scene.setCheats(seat, m_consoleCheats[static_cast<usize>(seat)]);
    }
    m_sounds->setCategoryScale(SoundCategory::Music, m_musicDuck.level());
    m_sounds->setCategoryScale(SoundCategory::Effects, 1);
    resetPlayInput();
    return true;
}

void Gauntlet::resetLegendsAdvice() {
    if (m_legendsAdvice) {
        *m_legendsAdvice = {};
    }
}

bool Gauntlet::keepVisitProgress(std::span<PartyMember> party) {
    return keepLegendsVisitProgress(
        m_play->world.imported(), party,
        [this](s32 player) -> const CharacterSave* { return m_play->scene.liveSave(player); });
}

bool Gauntlet::quitLegendsLevel() {
    const auto* native = dynamic_cast<const LegendsLevel*>(m_play->world.imported());
    if (!native) {
        return closeLegendsLevel(false);
    }
    const auto platform = native->platform();
    const auto tower = legendsTowerPath(platform, native->directory());
    if (!tower) {
        m_console.print("Native Tower files unavailable; keeping the current level open.");
        return false;
    }
    const auto visiting = m_play->scene.party();
    auto restored = m_play->scene.abandonedParty(visiting);
    for (auto& member : restored) {
        if (const auto* current = m_play->scene.liveSave(member.player)) {
            retainLegendsProgress(member.save, *current, platform);
        }
    }
    // On failure retain the original scene and unsaved awards. Never silently
    // send a native Quit Level to the parked Dark Legacy campaign.
    return openLegendsMap(m_console, {.platform = platform,
                                      .directory = *tower,
                                      .arrival = LegendsArrival::Retreat,
                                      .party = std::move(restored)});
}

void Gauntlet::finishLegendsTravel() {
    const auto* native = dynamic_cast<const LegendsLevel*>(m_play->world.imported());
    if (native && !native->destination()) {
        // Common total-party defeat returns Travel without an admitted native
        // portal. Restore the visit into its own Tower, not the parked GDL map.
        quitLegendsLevel();
        return;
    }
    if (!native || !native->destination()) {
        closeLegendsLevel();
        return;
    }
    if (auto completed = completedLegendsTravel(m_play->scene)) {
        Journey journey;
        journey.party = std::move(completed->party);
        journey.importedDestination =
            Journey::ImportedDestination{completed->platform, std::move(completed->destination)};
        journey.completion = Journey::Completion{LevelCompletion::resultsOnly(completed->bossLevel),
                                                 std::move(completed->results),
                                                 {1000, 100, 1000},
                                                 paths::utf8(completed->source.filename())};
        // Native bosses have already completed their own ceremony. Do not
        // dispatch the GameCube final-boss movie or completion-only shop route.
        for (MovieSource& movie : completed->movies) {
            journey.movies.add(std::move(movie));
        }
        m_play->scene.suspendForImportedLevel(true);
        if (m_legendsSounds) {
            m_legendsSounds->setCategoryPaused(SoundCategory::Music, true);
        }
        m_loadingPicture.load(renderDevice(), m_options.unpackedDirectory);
        m_loadingPicture.cover();
        m_journey = std::move(journey);
        resetPlayInput();
        return;
    }
    // Resolve beside the currently loaded extraction, never through an unrelated
    // installed copy. openLegendsMap builds the replacement before swapping.
    const std::filesystem::path path = native->directory().parent_path() / *native->destination();
    if (LegendsLoadingScreen::shownBefore(native->platform(), path)) {
        // The destination's game shows a screen of its own while it loads: the way there is
        // a journey, the level left keeping its party and its record until the map opens.
        Journey journey;
        journey.importedDestination = Journey::ImportedDestination{native->platform(), path, false};
        m_play->scene.suspendForImportedLevel(true);
        if (m_legendsSounds) {
            m_legendsSounds->setCategoryPaused(SoundCategory::Music, true);
        }
        m_loadingPicture.load(renderDevice(), m_options.unpackedDirectory);
        m_loadingPicture.cover();
        // Nothing stands between the level and that screen: it is up on the next frame.
        journey.presentationStarted = openImportedLoading(*journey.importedDestination);
        m_journey = std::move(journey);
        resetPlayInput();
        return;
    }
    if (!openLegendsMap(m_console, {.platform = native->platform(),
                                    .directory = path,
                                    .arrival = LegendsArrival::Departure})) {
        m_play->scene.recoverImportedDeparture();
        m_console.print("Native destination unavailable; this level and its rewards were kept. "
                        "Leave and re-enter the portal to retry, or use Quit Level for its Tower.");
        resetPlayInput();
    }
}

void Gauntlet::closeCompletedLegendsJourney() {
    renderDevice().waitIdle();
    m_play->scene.close();
    m_play->world.clear();
    m_legendsOrigin.reset();
    m_legendsEntryParty.clear();
    m_legendsTowerParty.clear();
    if (m_legendsSounds) {
        m_legendsSounds->stopAll();
        m_legendsSounds.reset();
    }
}

bool Gauntlet::saveLegendsCompletion() {
    // A journey that has recorded nothing leaves its party with the level it left.
    if (!m_journey || !m_journey->importedDestination ||
        !m_journey->importedDestination->recorded) {
        return false;
    }
    auto party = legendsCompletionParty(m_journey->party, m_afterLevel, m_select);
    autoSave(party);
    return true;
}

bool Gauntlet::openImportedLoading(const Journey::ImportedDestination& destination) {
    // Its sounds play on the game's own player, which outlives every level and journey. The
    // Legends music player does not: opening a map replaces it, under the screen.
    if (!m_legendsLoading.open(renderDevice(), destination.platform, destination.directory,
                               m_sounds.get())) {
        return false;
    }
    // The level left is heard no more under it, but for what its announcer is still saying.
    if (auto* left = dynamic_cast<LegendsLevel*>(m_play->world.imported())) {
        left->silenceScenery();
    }
    log::info("Legends loading screen before {}", paths::utf8(destination.directory.filename()));
    return true;
}

bool Gauntlet::updateImportedLoading(Journey& journey, f64 deltaSeconds) {
    if (!journey.presentationStarted) {
        journey.presentationStarted = true;
        // Its first frame is presented before its clock runs.
        return openImportedLoading(*journey.importedDestination);
    }
    return m_legendsLoading.active() &&
           m_legendsLoading.update(static_cast<f32>(deltaSeconds), m_play->world.imported());
}

void Gauntlet::finishImportedJourney(Journey journey) {
    const auto& destination = *journey.importedDestination;
    LegendsOpening opening{.platform = destination.platform,
                           .directory = destination.directory,
                           .arrival = LegendsArrival::Departure,
                           .entrySpoken = m_legendsLoading.spoke()};
    if (destination.recorded) {
        opening.party = journey.party;
        opening.completionRecorded = true;
    }
    // The screen stands, and its jingle plays, until the map has opened under it. Its last
    // frame may still be drawing when its pictures are let go.
    const bool opened = openLegendsMap(m_console, std::move(opening));
    renderDevice().waitIdle();
    m_legendsLoading.close();
    if (opened) {
        return;
    }
    if (!destination.recorded) {
        // Nothing was recorded or spent: the party is back in the level it tried to leave.
        if (m_legendsSounds) {
            m_legendsSounds->setCategoryPaused(SoundCategory::Music, false);
        }
        m_play->scene.recoverImportedDeparture();
        m_console.print("Native destination unavailable; this level and its rewards were kept. "
                        "Leave and re-enter the portal to retry, or use Quit Level for its Tower.");
        resetPlayInput();
        return;
    }
    // Keep the purchased inventory and save-slot choices if loading failed.
    // Done retries the same destination; Save/Load/Quit remain available.
    // Neither the tally nor completion grants run for a second time.
    const std::string failure =
        std::format("Native destination {} unavailable; retaining the completed party to retry",
                    paths::utf8(destination.directory));
    log::warn("{}", failure);
    m_console.print(failure);
    m_journey = std::move(journey);
    m_loadingPicture.cover();
    if (!m_select.openAfterLevel(renderDevice(), services(), m_journey->party, &m_play->world)) {
        log::warn("Native travel recovery menu unavailable; retaining the pending party.");
    }
    resetPlayInput();
}

} // namespace gdl::game
