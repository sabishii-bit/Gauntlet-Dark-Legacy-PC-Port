#include "game/scenes/play/PlayPartyFacade.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"

#include "game/characters/NameCheats.h"
#include "game/characters/Vitality.h"
#include "game/party/PartyMotion.h"
#include "game/party/PartyPickups.h"
#include "game/party/PlayerPowerups.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/shop/ShopOrders.h"
#include "game/shop/ShopPurchase.h"

namespace gdl::game {
void PlayPartyFacade::spawnParty(std::span<const PartyMember> party, const PlayOptions& options) {
    const WorldLocator* start = m_world->arrivalPoint(options.arrivalWorld, &m_towerAccess);
    Vec3 origin{0.0f, 0.0f, 0.0f};
    f32 yaw = 0.0f;
    if (start != nullptr) {
        origin = start->position;
        yaw = start->rotation.y;
    } else if (!options.position.has_value()) {
        log::warn("Tower: no entrance start point; the party stands at the origin");
    }
    origin = options.position.value_or(origin);
    yaw = options.yaw.value_or(yaw);
    const Vec3 sideways{portable::cos(yaw), 0.0f, -portable::sin(yaw)};
    const f32 first = -0.5f * static_cast<f32>(party.size() - 1) * PartyMotion::kStartSpacing;
    m_openingCount = static_cast<s32>(party.size());
    m_players.reserve(PlayOptions::kSeats);
    for (usize i = 0; i < party.size(); ++i) {
        const PartyMember& member = party[i];
        CharacterSave save = member.save;
        applyNameCheats(save);
        PlayerRuntime runtime;
        const Vec3 position =
            origin + sideways * (first + static_cast<f32>(i) * PartyMotion::kStartSpacing);
        runtime.actor.spawn(member.player, save, m_classes.stats(save.character), position, yaw);
        auto& progress = runtime.actor.save().progress();
        progress.promotedLevel = progress.appearanceLevel();
        runtime.actor.settle(m_world->collision());
        runtime.slot = member.slot;

        runtime.life =
            member.fallen && !m_world->isTower() ? PlayerLife::InTower : PlayerLife::Standing;
        runtime.entrySave = save;

        if (!m_world->isTower()) {
            runtime.resultsCheckpoint = member.resultsCheckpoint;
        }
        runtime.turbo.add(member.turbo);
        runtime.helpHeard = member.helpHeard;
        std::ranges::sort(runtime.helpHeard);
        m_players.push_back(std::move(runtime));
    }
}

std::optional<std::filesystem::path> PlayPartyFacade::seatFigureDirectory(s32 seat) const {
    for (const PlayerRuntime& runtime : m_players) {
        if (runtime.actor.player() == seat && runtime.figure != nullptr) {
            return runtime.figure->directory();
        }
    }
    return std::nullopt;
}

bool PlayPartyFacade::weaponHeld(s32 player) const {
    for (const PlayerRuntime& runtime : m_players) {
        if (runtime.actor.player() == player && runtime.figure != nullptr) {
            const bool hidden = runtime.move.weaponHidden();
            return runtime.figure->heldWeaponBound() && !hidden;
        }
    }
    return false;
}

bool PlayPartyFacade::fallen(s32 player) const {
    const auto* member = runtime(player);
    return member != nullptr && member->life != PlayerLife::Standing;
}

const TurboMeter* PlayPartyFacade::turboMeter(s32 player) const {
    const auto* member = runtime(player);
    return member == nullptr ? nullptr : &member->turbo;
}

void PlayPartyFacade::awardExperience(s32 player, s32 amount, bool kill) {
    PartyRecords::award(m_players, player, amount, kill, m_world->level());
}

const CharacterSave* PlayPartyFacade::liveSave(s32 player) const {
    const auto* member = runtime(player);
    return member ? &member->actor.save() : nullptr;
}
bool PlayPartyFacade::replaceSave(s32 player, CharacterSave save) {
    if (auto* current = mutableSave(player)) {
        *current = std::move(save);
        return true;
    }
    return false;
}
CharacterSave* PlayPartyFacade::mutableSave(s32 player) {
    for (PlayerRuntime& runtime : m_players) {
        if (runtime.actor.player() == player) {
            return &runtime.actor.save();
        }
    }
    return nullptr;
}

void PlayPartyFacade::restat(s32 player) {
    for (PlayerRuntime& runtime : m_players) {
        if (runtime.actor.player() == player) {
            runtime.actor.restat(m_classes.stats(runtime.actor.save().character));
        }
    }
}

std::vector<LevelResults> PlayPartyFacade::levelResults() const {
    return PartyRecords::results(m_players);
}

std::vector<PartyMember> PlayPartyFacade::party() const {
    auto party = PartyRecords::members(m_players);
    if (m_world != nullptr && m_world->isTower()) {
        for (auto& member : party) {
            member.resultsCheckpoint.reset();
        }
    }
    return party;
}

std::vector<PartyMember> PlayPartyFacade::abandonedParty(std::span<const PartyMember> party) const {
    return PartyRecords::abandoned(m_players, party);
}

std::vector<PortalVisitor>
PlayPartyFacade::portalVisitors(const SessionInputs::Frame* inputs) const {
    std::vector<PortalVisitor> standing;
    standing.reserve(m_players.size());
    for (usize i = 0; i < m_players.size(); ++i) {
        if (!isDown(i) && !m_players[i].ghost) {
            const auto player = static_cast<usize>(m_players[i].actor.player());
            standing.push_back(PortalVisitor{
                m_players[i].actor.position(), m_players[i].actor.radius(), static_cast<s32>(i),
                inputs != nullptr && (player >= inputs->size() || !(*inputs)[player].move.any())});
        }
    }
    return standing;
}

void PlayPartyFacade::setSaveSlot(s32 player, std::optional<usize> slot) {
    for (auto& runtime : m_players) {
        if (runtime.actor.player() == player) {
            runtime.slot = slot;
            return;
        }
    }
}

PlayOptions PlayPartyFacade::reentry() const {
    PlayOptions options;
    if (!m_level.isOpen() || m_world == nullptr || !m_world->isTower()) {
        return options;
    }

    options.welcome = false;
    options.gatewayScroll = false;

    Vec3 total{0.0f};
    s32 standing = 0;
    for (const PlayerRuntime& runtime : m_players) {
        if (runtime.life == PlayerLife::Standing) {
            total += runtime.actor.position();
            ++standing;
        }
    }
    if (standing > 0 && m_world->usesTowerScripts()) {
        const u32 marker = LevelWorld::closestTowerMarker(
            m_world->layout(), total / static_cast<f32>(standing), TowerAccess{party()});

        options.arrivalWorld = static_cast<u32>(TowerAccess::kMarkerWorlds[marker]);
    }
    return options;
}

const PlayerActor* PlayPartyFacade::actor(s32 player) const {
    const auto* member = runtime(player);
    return member == nullptr ? nullptr : &member->actor;
}

const PlayerAnimator* PlayPartyFacade::animator(s32 player) const {
    const auto* member = runtime(player);
    if (member == nullptr || !member->figure || !member->figure->animator().bound()) {
        return nullptr;
    }
    return &member->figure->animator();
}

s32 PlayPartyFacade::familiarTier(s32 player) const {
    const auto* member = runtime(player);
    return member && member->figure ? member->figure->familiarTier() : 0;
}

usize PlayPartyFacade::standingCount() const {
    return static_cast<usize>(std::ranges::count_if(m_players, [](const PlayerRuntime& player) {
        return player.life == PlayerLife::Standing;
    }));
}

bool PlayPartyFacade::appendDigest(NativeStateDigest& digest, const HistoryRecord* data) const {
    digest.wide(m_players.size());
    for (usize i = 0; i < m_players.size(); ++i) {
        const auto& live = m_players[i];
        if (data) {
            const auto& [simulation, previous, figure, figureState, mikey, glow, weaponGlow,
                         deathHeldEffect] = data->players[i];
            digest.values(simulation, previous);
            digest.flag(figure != nullptr);
            if (figure && !figure->appendLocalDigest(digest, figureState)) {
                return false;
            }
            digest.values(mikey, glow, weaponGlow, deathHeldEffect);
        } else {
            digest.values(live.simulation(), live.previous);
            digest.flag(live.figure != nullptr);
            if (live.figure && !live.figure->appendNativeDigest(digest)) {
                return false;
            }
            digest.flag(live.mikeyFigure != nullptr);
            if (live.mikeyFigure) {
                digest.value(*live.mikeyFigure);
            }
            digest.values(live.glow, live.weaponGlow, live.deathHeldEffect);
        }
    }
    return digest.good();
}
void PlayPartyFacade::saveLocal(HistoryRecord& data) const {
    data.players.resize(m_players.size());
    for (usize i = 0; i < m_players.size(); ++i) {
        const auto& live = m_players[i];
        auto& player = data.players[i];
        player.simulation = live.simulation();
        player.previous = live.previous;
        player.figure = live.figure.get();
        if (live.figure != nullptr) {
            live.figure->saveLocal(player.figureState);
        }
        if (live.mikeyFigure != nullptr) {
            player.mikey = *live.mikeyFigure;
        } else {
            player.mikey.reset();
        }
        player.glow = live.glow;
        player.weaponGlow = live.weaponGlow;
        player.deathHeldEffect = live.deathHeldEffect;
    }
}
bool PlayPartyFacade::admits(const HistoryRecord& data, const TowerCeremonies& ceremonies) const {
    if (data.players.size() != m_players.size()) {
        return false;
    }
    for (usize i = 0; i < m_players.size(); ++i) {
        const auto& player = data.players[i];

        if (player.simulation.actor.player() != m_players[i].actor.player() ||
            !ceremonies.ownsFigure(m_players, i, player.figure) ||
            (player.figure != nullptr && !player.figure->canRestoreLocal(player.figureState))) {
            return false;
        }
    }
    return true;
}
void PlayPartyFacade::restoreLocal(const HistoryRecord& data, TowerCeremonies& ceremonies) {
    for (usize i = 0; i < m_players.size(); ++i) {
        const auto& player = data.players[i];
        auto& live = m_players[i];
        ceremonies.activateFigure(m_players, i, player.figure);
        live.simulation() = player.simulation;
        live.previous = player.previous;
        if (live.figure != nullptr) {
            live.figure->restoreLocal(player.figureState);
        }
        if (player.mikey) {
            if (!live.mikeyFigure) {
                live.mikeyFigure = std::make_unique<MikeyFigure>(*player.mikey);
            } else {
                *live.mikeyFigure = *player.mikey;
            }
        } else {
            live.mikeyFigure.reset();
        }
        live.glow = player.glow;
        live.weaponGlow = player.weaponGlow;
        live.deathHeldEffect = player.deathHeldEffect;

        live.ghost = cheats(live.actor.player()).noclip;
    }
}
void PlayPartyFacade::addMember(PlayerRuntime player) {
    m_players.push_back(std::move(player));
}
usize PlayPartyFacade::joinedCount() const {
    return static_cast<usize>(std::ranges::count_if(
        m_players, [](const PlayerRuntime& player) { return !player.departed; }));
}
bool PlayPartyFacade::allDeparted() const {
    return !empty() && std::ranges::all_of(
                           m_players, [](const PlayerRuntime& player) { return player.departed; });
}
bool PlayPartyFacade::animateEntrance(s32 ticks, f32 seconds) {
    const bool entering = std::ranges::any_of(m_players, [](const auto& member) {
        return !member.departed && member.figure && member.figure->animator().entering();
    });
    for (auto& player : m_players) {
        if (!player.departed && player.figure) {
            player.figure->animate(0, ticks, seconds);
        }
    }
    return entering;
}
void PlayPartyFacade::setGhost(s32 seat, bool ghost) {
    for (auto& player : m_players) {
        if (player.actor.player() == seat) {
            player.ghost = ghost;
        }
    }
}

std::vector<CameraSubject> PlayPartyFacade::loadFigures(RenderDevice& device, LevelWorld& world,
                                                        ItemArchive& weapons) {
    std::vector<CameraSubject> subjects;
    subjects.reserve(m_players.size());
    for (PlayerRuntime& runtime : m_players) {
        const auto size = world.imported() && !world.imported()->playerLevelGrowth()
                              ? PlayerFigure::LevelSize::LevelOne
                              : PlayerFigure::LevelSize::Progression;
        runtime.figure = PlayerFigure::load(device, m_level.services().unpackedRoot,
                                            runtime.actor.save(), Entrance::Play, size);
        if (runtime.figure != nullptr) {
            runtime.figure->setCompanionPowerups(
                device, world.powerups(), runtime.actor.save().progress().inventory, &weapons);
        }
        subjects.push_back(CameraSubject{runtime.actor.position(), runtime.actor.followPoint(),
                                         runtime.actor.height() * 0.5f});
    }
    return subjects;
}

std::vector<CameraSubject> PlayPartyFacade::relocate(const Vec3& position) {
    constexpr f32 kLift = 1.0f;
    std::vector<CameraSubject> subjects;
    for (PlayerRuntime& runtime : m_players) {
        if (runtime.life != PlayerLife::Standing) {
            continue;
        }

        const auto apart = static_cast<f32>(subjects.size()) * PartyMotion::kStartSpacing;
        runtime.actor.place(position + Vec3{apart, kLift, 0.0f});
        runtime.actor.settle(m_world->collision());
        runtime.fixtureSpot.reset();
        subjects.push_back(CameraSubject{runtime.actor.position(), runtime.actor.followPoint(),
                                         runtime.actor.height() * 0.5f});
    }
    return subjects;
}

bool PlayPartyFacade::registerSnapshot(const HistoryRecord& saved,
                                       NativeStateResources& resources) {
    for (const auto& player : saved.players) {
        if (player.mikey && !player.mikey->registerNativeResources(resources)) {
            return false;
        }
    }
    return true;
}
bool PlayPartyFacade::registerFigures(NativeStateResources& resources) const {
    for (const auto& figure : m_retired) {
        if (!figure->registerNativeResources(resources)) {
            return false;
        }
    }
    for (const auto& player : m_players) {
        if (player.figure && !player.figure->registerNativeResources(resources)) {
            return false;
        }
        if (player.mikeyFigure && !player.mikeyFigure->registerNativeResources(resources)) {
            return false;
        }
    }
    return true;
}
bool PlayPartyFacade::presentationReady() const {
    return std::ranges::all_of(m_players, [](const auto& player) {
        return player.departed || (player.figure != nullptr && player.figure->animator().bound());
    });
}

bool PlayPartyFacade::anyButton(const SessionInputs::Frame& inputs) const {
    return std::ranges::any_of(m_players, [&inputs](const PlayerRuntime& runtime) {
        const PlayerActor& actor = runtime.actor;
        const auto player = static_cast<usize>(actor.player());
        return !runtime.departed && player < inputs.size() &&
               (inputs[player].menu.select || inputs[player].menu.back ||
                inputs[player].menu.start);
    });
}

bool PlayPartyFacade::timeStopped() const {
    return PlayerPowerups::timeStopped(m_players);
}
void PlayPartyFacade::onFallen(usize i) {
    m_players[i].mikey.clear();
    m_players[i].mikeyFigure.reset();
    if (m_device != nullptr) {
        PartyPickups::dropKeys(*m_device, *m_world, m_players[i]);
    }

    m_players[i].towerPrompt = !m_world->isTower();
}

void PlayPartyFacade::cull(usize index) {
    auto& runtime = m_players[index];
    const s32 seat = runtime.actor.player();
    runtime.arrival = {};
    for (auto& player : m_players) {
        player.arrival.departed(seat);
    }
    runtime.departed = true;
    runtime.actor.update({}, 0, 0, nullptr);
    runtime.capture.clear();
    runtime.transport.clear();
    runtime.knockback.clear();
    runtime.meleeFacing.reset();
    runtime.attackStep.reset();
    runtime.life = PlayerLife::InTower;
    runtime.towerPrompt = false;
    runtime.mikey.clear();
    runtime.mikeyFigure.reset();
    runtime.move = {};
    runtime.pojoTurbo = false;
    runtime.rammed.clear();
    runtime.deathHeld = -1;
    runtime.deathDrainTicks = 0;
    runtime.deathHaloHeard = false;
}

void PlayPartyFacade::waitInTower(usize i, PartyMotion::Level& level) {
    auto& runtime = m_players[i];
    if (runtime.life != PlayerLife::InTower) {
        runtime.life = PlayerLife::InTower;
        level.perform(i, PartyMotion::Action::Fallen);
    }
    runtime.towerPrompt = false;
}

bool PlayPartyFacade::animateDeparture(s32 ticks, f32 seconds, bool nativeDeparture,
                                       PartyMotion::Level& level) {
    bool dying = false;
    for (usize i = 0; i < size(); ++i) {
        PlayerRuntime& runtime = m_players[i];
        if (runtime.life != PlayerLife::Dying) {
            if (nativeDeparture && runtime.life == PlayerLife::Standing && runtime.figure) {
                runtime.figure->animateDeparture(seconds);
            }
            continue;
        }
        if (runtime.figure != nullptr) {
            runtime.figure->animate(0.0f, ticks, seconds, PlayerDeed::Die);
        }
        if (runtime.figure == nullptr || runtime.figure->animator().dead()) {
            runtime.life = PlayerLife::InTower;
            level.perform(i, PartyMotion::Action::Fallen);
        } else {
            dying = true;
        }
    }
    return dying;
}

void PlayPartyFacade::restoreChallengeParty(std::span<const PartyMember> party,
                                            const Vec3& returnPosition) {
    restoreImportedParty(party, {.position = returnPosition});
}

void PlayPartyFacade::restoreImportedParty(std::span<const PartyMember> party,
                                           const ImportedReturn& place) {
    const bool leaderStands =
        place.leader && std::ranges::any_of(m_players, [&](const auto& runtime) {
            return runtime.actor.player() == *place.leader &&
                   runtime.life == PlayerLife::Standing &&
                   std::ranges::find(party, *place.leader, &PartyMember::player) != party.end();
        });
    usize standing = leaderStands ? 1 : 0;
    for (auto& runtime : m_players) {
        const auto member = std::ranges::find(party, runtime.actor.player(), &PartyMember::player);
        if (member == party.end()) {
            continue;
        }
        runtime.actor.save() = member->save;
        runtime.slot = member->slot;
        runtime.helpHeard = member->helpHeard;
        if (member->resultsCheckpoint) {
            runtime.resultsCheckpoint = member->resultsCheckpoint;
            runtime.levelKills = 0;
        }
        if (runtime.life == PlayerLife::Standing) {
            const bool leads = leaderStands && runtime.actor.player() == *place.leader;
            const usize slot = leads ? 0 : standing++;
            runtime.actor.place(place.position +
                                Vec3{static_cast<f32>(slot) * PartyMotion::kStartSpacing, 0, 0});
            if (leads) {
                runtime.actor.turnTo(place.yaw);
            }
            runtime.actor.settle(m_world->collision());
        }
    }
}
s32 PlayPartyFacade::partyCount(s32 present) const {
    return m_partyCountOverride.has_value() ? std::clamp(*m_partyCountOverride, 1, kPlayerCount)
                                            : present;
}
const ConsoleCheats& PlayPartyFacade::cheats(s32 player) const {
    static constexpr ConsoleCheats kNone{};
    return player < 0 || player >= kPlayerCount ? kNone : m_cheats[static_cast<usize>(player)];
}
void PlayPartyFacade::setCheats(s32 seat, const ConsoleCheats& cheats) {
    if (seat >= 0 && seat < kPlayerCount) {
        m_cheats[static_cast<usize>(seat)] = cheats;
    }
}
void PlayPartyFacade::openAccess(std::span<const PartyMember> party) {
    m_towerAccess = m_world->isTower() ? TowerAccess{party} : TowerAccess{};
}
bool PlayPartyFacade::towerNoticeDue(f32 seconds) {
    constexpr f32 kDelay = 3.0f;
    m_towerNoticeSeconds += seconds;
    return m_towerNoticeSeconds >= kDelay;
}

void PlayPartyFacade::observeLevels() {
    m_levels.clear();
    for (const auto& player : m_players) {
        m_levels.observe(player.actor.player(), experienceLevel(player.actor.save().experience()));
    }
}
std::optional<s32> PlayPartyFacade::applyLevelGain(usize index) {
    if (m_players[index].departed) {
        return std::nullopt;
    }
    auto& actor = m_players[index].actor;
    auto& save = actor.save();
    const auto change = m_levels.observe(actor.player(), experienceLevel(save.experience()));
    if (!change || !change->gained()) {
        return std::nullopt;
    }
    constexpr s32 kLevelUpHealth = 100;
    addHealth(save, kLevelUpHealth);
    return change->to;
}
void PlayPartyFacade::hurt(usize index, f32 damage, HurtKind kind, HurtSource source,
                           const PartyDamage::Context& context, const PlayerHealth::Events& events,
                           const PlayerImpact& impact, bool armorAbsorbed) {
    auto& runtime = m_players[index];
    PartyDamage::hurt(m_health, runtime, damage, kind, source, context, events, impact,
                      armorAbsorbed ? nullptr : m_classes.stats(runtime.actor.save().character));
}
void PlayPartyFacade::saveControl(PlayControlState& out) const {
    out.gameOver = m_gameOver;
    out.health = m_health;
    out.levels = m_levels;
    out.pickups = m_pickups;
    out.towerAccess = m_towerAccess;
    out.cheats = m_cheats;
    out.partyCountOverride = m_partyCountOverride;
    out.fixedRoster = m_fixedRoster;
    out.towerNoticeSeconds = m_towerNoticeSeconds;
}
void PlayPartyFacade::restoreControl(const PlayControlState& in) {
    m_gameOver = in.gameOver;
    m_health = in.health;
    m_levels = in.levels;
    m_pickups = in.pickups;
    m_towerAccess = in.towerAccess;
    m_cheats = in.cheats;
    m_partyCountOverride = in.partyCountOverride;
    m_fixedRoster = in.fixedRoster;
    m_towerNoticeSeconds = in.towerNoticeSeconds;
}

bool PlayPartyFacade::trade(usize index, const ShopCatalog& catalog, const ShopOrder& order,
                            u64 epoch, u64 tick) {
    auto& member = m_players[index];
    const s32 seat = member.actor.player();
    CharacterSave& save = member.actor.save();
    const ClassStats* stats = m_classes.stats(save.character);
    if (stats == nullptr) {
        return false;
    }
    const ShopResult result = applyShopOrder(save, *stats, catalog, order,
                                             towerShopPotion(epoch, tick, static_cast<u8>(seat)));
    if (result != ShopResult::Bought && result != ShopResult::Sold) {
        return false;
    }
    restat(seat);
    return true;
}
bool PlayPartyFacade::noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw) {
    for (PlayerRuntime& runtime : m_players) {
        if (runtime.actor.player() != player) {
            continue;
        }
        if (runtime.departed || runtime.life != PlayerLife::Standing) {
            return false;
        }
        runtime.actor.place(runtime.actor.position() + offset);
        if (yaw.has_value()) {
            runtime.actor.turnTo(*yaw);
        }
        runtime.fixtureSpot.reset();
        return true;
    }
    return false;
}
void PlayPartyFacade::holdHealthToLimit() {
    const ImportedLevel* imported = m_world->imported();
    for (PlayerRuntime& player : m_players) {
        if (player.departed) {
            continue;
        }
        const s32 level = experienceLevel(player.actor.save().experience());
        PlayerHealth::holdToLimit(std::span{&player, 1}, imported != nullptr
                                                             ? imported->healthLimit(level)
                                                             : kHealthLimit);
    }
}

void PlayPartyFacade::praiseStreaks(f32 seconds, bool wizard, const MechanicsFacade& mechanics,
                                    LevelSoundscape& audio) {
    for (PlayerRuntime& runtime : m_players) {
        if (runtime.departed) {
            continue;
        }
        s32& best = runtime.actor.save().progress().lifetime.bestStreak;
        best = std::max(best, runtime.streak.count());
        const f32 quiet =
            mechanics.quietWindow(runtime.streak.count()).value_or(MeleeStreak::kOriginalQuiet);
        const std::string_view praise = runtime.streak.step(seconds, quiet);
        if (!praise.empty() && !wizard && audio.narrationRoom(MeleeStreak::kWait)) {
            const auto audioScope =
                audio.soundScope({34, 0, 1, static_cast<u8>(runtime.actor.player())}, 2);
            audio.queueNarration(praise, LevelSoundscape::Narrator::Primary);
        }
    }
}

void PlayPartyFacade::raiseLegendGlow(s32 bearer) {
    for (PlayerRuntime& runtime : m_players) {
        if (runtime.departed) {
            continue;
        }
        runtime.glow.raise(runtime.actor.player() == bearer ? BodyGlow::kBearer
                                                            : BodyGlow::kOthers);
    }
}
std::vector<CameraSubject> PlayPartyFacade::move(std::span<const PlayInput> inputs, bool held,
                                                 std::span<const f32> yaws, s32 ticks, f32 seconds,
                                                 PartyMotion::Level& level) {
    std::vector<PlayerActor> importedBefore;
    std::vector<bool> importedCaptured;
    if (m_world->imported()) {
        importedBefore.reserve(m_players.size());
        importedCaptured.reserve(m_players.size());
        for (const auto& player : m_players) {
            importedBefore.push_back(player.actor);
            importedCaptured.push_back(player.capture.active());
        }
    }
    std::vector<CameraSubject> subjects = step(inputs, held, yaws, ticks, seconds, level);
    if (auto* imported = m_world->imported()) {
        for (usize i = 0; i < m_players.size(); ++i) {
            auto& player = m_players[i];
            if (player.departed || player.life != PlayerLife::Standing || player.ghost ||
                player.combo.riding || importedCaptured[i] || player.capture.active() ||
                player.transport.active()) {
                continue;
            }
            auto& actor = player.actor;
            if (!held) {
                imported->touchScenery(actor.player(), importedBefore[i].position(),
                                       actor.position(), actor.radius(), actor.height());
            }
            const Vec3 corrected = imported->resolveMovement(
                importedBefore[i].position(), actor.position(), actor.radius(), actor.height());
            if (glm::distance(corrected, actor.position()) > .00001f ||
                !std::isfinite(corrected.x) || !std::isfinite(corrected.y) ||
                !std::isfinite(corrected.z)) {
                actor.correctSceneryStep(importedBefore[i], corrected, seconds,
                                         m_world->collision());
            }
            subjects[i] = {actor.position(), actor.followPoint(), actor.height() * .5f};
        }
    }
    return subjects;
}

void PlayPartyFacade::updateImported(ImportedLevel& imported, f32 seconds,
                                     const SessionInputs::Frame& inputs) {
    std::vector<PlayerActor*> standing;
    u32 interactionButtons = 0;
    for (auto& player : m_players) {
        if (!player.departed && player.life == PlayerLife::Standing && !player.ghost) {
            standing.push_back(&player.actor);
            const auto seat = player.actor.player();
            if (seat >= 0 && static_cast<usize>(seat) < inputs.size()) {
                const auto& input = inputs[static_cast<usize>(seat)];
                if (input.menu.select || input.attackPressed) {
                    interactionButtons |= 1U << seat;
                }
            }
        }
    }
    imported.interactionButtons(interactionButtons);
    imported.updateParty(standing, seconds,
                         m_level.services().config == nullptr ||
                             m_level.services().config->combat.autoActivateItems);
}
std::vector<PlayerActor*> PlayPartyFacade::standingActors(bool includeGhosts) {
    std::vector<PlayerActor*> standing;
    for (auto& player : m_players) {
        if (!player.departed && player.life == PlayerLife::Standing &&
            (includeGhosts || !player.ghost)) {
            standing.push_back(&player.actor);
        }
    }
    return standing;
}
void PlayPartyFacade::holdImportedParty(ImportedLevel& imported) {
    auto standing = standingActors(false);
    imported.holdParty(standing);
}
bool PlayPartyFacade::placeOpeningParty(ImportedLevel& imported) {
    auto standing = standingActors(false);
    return imported.placeOpeningParty(standing);
}
void PlayPartyFacade::defeatImportedBoss(ImportedLevel& imported, const Vec3& position) {
    auto survivors = standingActors(true);
    imported.bossDefeated(position, survivors);
}
PlayPartyFacade::Transfer PlayPartyFacade::transport(usize i, s32 ticks,
                                                     const LevelTransporters& gates,
                                                     const PlayCameraFacade& cameras) {
    auto& runtime = m_players[i];
    auto& actor = runtime.actor;
    auto& transport = runtime.transport;
    if (runtime.life != PlayerLife::Standing || runtime.capture.active() || runtime.ghost) {
        transport.clear();
        return Transfer::None;
    }
    if (transport.active()) {
        if (auto destination = transport.update(ticks)) {
            if (const auto floor = m_world->collision().floorAt(*destination, 4.0f, 10.0f)) {
                destination->y = floor->y + PlayerActor::kFootClearance;
                actor.place(*destination);
                return Transfer::Arrived;
            }
            transport.cancel();
        }
        return Transfer::None;
    }
    const bool entering = runtime.figure != nullptr && runtime.figure->animator().entering();
    const auto source = gates.contact(actor.position(), actor.radius(), actor.height());
    transport.observeContact(source.has_value());
    if (!source || !transport.armed() || entering) {
        return Transfer::None;
    }
    if (const auto destination = gates.landing(*source, actor.radius(), m_world->collision(),
                                               cameras.cameraFor(actor), cameras.worldView());
        destination && transport.begin(*destination)) {
        return Transfer::Left;
    }
    return Transfer::None;
}

void PlayPartyFacade::updateFigures(f32 seconds, EffectTrees& effects) {
    if (m_device != nullptr) {
        PartyFigures::greetGems(*m_device, m_players, m_world->powerups(), effects);
        PartyFigures::updateDecoys(*m_device, m_players, m_world->powerups(), seconds, effects);
    }
}

TowerCeremonies::Scene PlayPartyFacade::ceremonyScene(LevelSoundscape& audio, EffectTrees& effects,
                                                      ItemArchive& weapons) {
    return {
        *m_device, *m_world, m_players, audio, effects, weapons, m_level.services().unpackedRoot};
}

}
