#include "game/scenes/ConsoleStageFacade.h"

#include <span>

#include "engine/assets/WorldData.h"
#include "engine/core/Assert.h"
#include "engine/core/Types.h"

#include "game/party/PartyRecords.h"
#include "game/party/PlayerRuntime.h"
#include "game/rollback/SharedConsoleWords.h"
#include "game/scenes/SharedConsoleVerbs.h"

namespace gdl::game {
ConsoleCheats ConsoleStageFacade::cheats(s32 seat) const {
    return m_party.cheats(seat);
}

void ConsoleStageFacade::setCheats(s32 seat, const ConsoleCheats& cheats) {
    m_combat.setCheats(seat, cheats);
}

const CharacterSave& ConsoleStageFacade::save(s32 seat) const {
    const CharacterSave* live = m_party.liveSave(seat);
    GDL_VERIFY(live != nullptr, "A console action's seat is found in the party before it runs");
    return *live;
}

const PlayerActor* ConsoleStageFacade::actor(s32 seat) const {
    return m_party.actor(seat);
}

std::optional<s32> ConsoleStageFacade::fittingAward(const CharacterSave& save, s32 amount) const {
    return PartyRecords::fittingAward(m_level.world()->level(), save, amount);
}

std::vector<const CharacterSave*> ConsoleStageFacade::comboPartners(s32 seat) const {
    std::vector<const CharacterSave*> partners;
    for (const PlayerRuntime& runtime : m_party.members()) {
        if (runtime.actor.player() != seat || !runtime.combo.active()) {
            continue;
        }
        const s32 partner = runtime.combo.partner;
        if (partner >= 0 && static_cast<usize>(partner) < m_party.size()) {
            partners.push_back(&m_party.member(static_cast<usize>(partner)).actor.save());
        }
    }
    return partners;
}

void ConsoleStageFacade::awardExperience(s32 seat, s32 amount) {
    m_party.awardExperience(seat, amount, false);
}

void ConsoleStageFacade::restat(s32 seat) {
    m_party.restat(seat);
}

s32 ConsoleStageFacade::killEveryone() {
    s32 fallen = 0;
    for (s32 seat = 0; seat < PlayLevelContext::kPlayerCount; ++seat) {
        fallen += m_encounter.kill(seat) ? 1 : 0;
    }
    return fallen;
}

bool ConsoleStageFacade::relocate(const Vec3& position) {
    return m_cameras.relocate(position);
}

void ConsoleStageFacade::requestTravel(const ConsoleTravelRequest& request, s32 seat) {
    m_travel.requestTravel(request, m_party.actor(seat));
}

bool ConsoleStageFacade::isTower() const {
    return m_level.world()->isTower() || m_level.world()->isImportedTower();
}

const LevelRef& ConsoleStageFacade::level() const {
    return m_level.world()->ref();
}

std::optional<LevelRef> ConsoleStageFacade::levelNamed(std::string_view name) const {
    if (name == "TOWER") {
        return LevelRef::tower();
    }
    const LevelCatalog* levels = m_level.services().levels;
    return levels != nullptr ? levels->byName(name) : std::nullopt;
}

std::optional<LevelRef>
ConsoleStageFacade::expansionMap(std::string_view name,
                                 std::optional<std::string_view> platform) const {
    if (m_play != PlayOutputFacade::ConsolePlay::Shared || !m_gateways) {
        return std::nullopt;
    }
    return m_gateways->resolveMap(name, platform);
}

bool ConsoleStageFacade::inExpansion() const {
    return m_level.world()->imported() != nullptr;
}

const WorldCollision& ConsoleStageFacade::collision() const {
    return m_level.world()->collision();
}

bool ConsoleStageFacade::placeItem(std::string_view name, const Vec3& position) {
    return m_console.placeItem(name, position);
}

bool ConsoleStageFacade::spawnObject(const LevelRef& level, std::string_view name,
                                     const Vec3& position, f32 yaw) {
    if (level.directory.empty()) {
        return false;
    }
    return m_console.spawnObject(level, name, position, yaw);
}

bool ConsoleStageFacade::borrowItems(const LevelRef& level) {
    return m_console.borrowItems(level) != nullptr;
}
std::optional<s32> ConsoleStageFacade::spawnGenerator(s32 kind, s32 tier, const Vec3& spot, f32 yaw,
                                                      const LevelRef* source,
                                                      const ItemInfo* record) {
    return m_console.spawnGenerator(kind, tier, spot, yaw, source, record);
}
bool ConsoleStageFacade::borrowVoices(const LevelRef& from) {
    WorldData data;
    if (!data.load(m_level.services().unpackedRoot / from.worldDataFile())) {
        return false;
    }
    const LevelInfo* level = data.level(from.name);
    return level != nullptr &&
           m_console.borrowOpponentSounds(*level, data.audio(level->audioIndex));
}

bool ConsoleStageFacade::loadLayout(const LevelRef& from, WorldLayout& layout) const {
    return layout.load(m_level.services().unpackedRoot / from.directory);
}

bool ConsoleStageFacade::spawnRoom() const {
    return m_play == PlayOutputFacade::ConsolePlay::Offline ||
           m_console.consoleSpawns() < kMaximumConsoleSpawns;
}

void ConsoleStageFacade::countSpawn() {
    m_console.countSpawn();
}

std::vector<EnemyView> ConsoleStageFacade::opponentViews() const {
    return m_combat.opponents().views(m_party.members());
}

std::string ConsoleStageFacade::apply(const ConsoleAction& action) {
    if (!(m_play == PlayOutputFacade::ConsolePlay::Shared ? action.valid() : action.admitted()) ||
        !m_level.isOpen() || m_level.world() == nullptr || !m_level.hasDevice()) {
        return "No active scene for that console command.";
    }
    std::vector<std::string> words = splitConsoleWords(action.line);
    for (char& letter : words.front()) {
        if (letter >= 'A' && letter <= 'Z') {
            letter = static_cast<char>(letter - 'A' + 'a');
        }
    }
    const auto arguments = std::span<const std::string>{words}.subspan(1);
    const s32 player = action.seat;
    if (m_party.liveSave(player) == nullptr) {
        return "That player is no longer in the party.";
    }
    if (m_travel.consoleTravel() || m_travel.leaving()) {
        return "The party is already on its way.";
    }
    const SharedConsoleVerb* verb = sharedConsoleVerb(words.front());
    if (verb == nullptr) {
        return "Unknown shared console command.";
    }
    return verb->apply(*this, player, arguments);
}
}
