#include "game/scenes/ConsoleStage.h"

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
    return m_session.cheats(seat);
}

void ConsoleStageFacade::setCheats(s32 seat, const ConsoleCheats& cheats) {
    m_combat.setCheats(seat, cheats);
}

CharacterSave& ConsoleStageFacade::save(s32 seat) {
    CharacterSave* live = m_party.liveSave(seat);
    GDL_VERIFY(live != nullptr, "A console action's seat is found in the party before it runs");
    return *live;
}

const PlayerActor* ConsoleStageFacade::actor(s32 seat) const {
    return m_party.actor(seat);
}

std::optional<s32> ConsoleStageFacade::fittingAward(const CharacterSave& save, s32 amount) const {
    return PartyRecords::fittingAward(m_session.world()->level(), save, amount);
}

std::vector<const CharacterSave*> ConsoleStageFacade::comboPartners(s32 seat) const {
    std::vector<const CharacterSave*> partners;
    for (const PlayerRuntime& runtime : m_party.members()) {
        if (runtime.actor.player() != seat || !runtime.combo.active()) {
            continue;
        }
        const s32 partner = runtime.combo.partner;
        if (partner >= 0 && static_cast<usize>(partner) < m_party.size()) {
            partners.push_back(&m_party.actorAt(static_cast<usize>(partner)).save());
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

std::vector<CharacterSave*> ConsoleStageFacade::presentSaves() {
    std::vector<CharacterSave*> saves;
    for (PlayerRuntime& runtime : m_party.simulation()) {
        if (!runtime.departed) {
            saves.push_back(&runtime.actor.save());
        }
    }
    return saves;
}

s32 ConsoleStageFacade::killEveryone() {
    s32 fallen = 0;
    for (s32 seat = 0; seat < PlaySessionContext::kPlayerCount; ++seat) {
        fallen += m_encounter.kill(seat) ? 1 : 0;
    }
    return fallen;
}

bool ConsoleStageFacade::relocate(const Vec3& position) {
    return m_cameras.relocate(position);
}

void ConsoleStageFacade::requestTravel(const ConsoleTravelRequest& request, s32 seat) {
    m_session.requestTravel(request, m_party.actor(seat));
}

bool ConsoleStageFacade::isTower() const {
    return m_session.world()->isTower();
}

const LevelRef& ConsoleStageFacade::level() const {
    return m_session.world()->ref();
}

std::optional<LevelRef> ConsoleStageFacade::levelNamed(std::string_view name) const {
    if (name == "TOWER") {
        return LevelRef::tower();
    }
    const LevelCatalog* levels = m_session.services().levels;
    return levels != nullptr ? levels->byName(name) : std::nullopt;
}

const WorldCollision& ConsoleStageFacade::collision() const {
    return m_session.world()->collision();
}

RenderDevice& ConsoleStageFacade::device() {
    return *m_session.device();
}

bool ConsoleStageFacade::placeItem(std::string_view name, const Vec3& position) {
    return m_session.world()->placeItem(*m_session.device(), name, position);
}

bool ConsoleStageFacade::spawnObject(const LevelRef& level, std::string_view name,
                                     const Vec3& position, f32 yaw) {
    return m_console.spawnObject(level, name, position, yaw);
}

ItemArchive* ConsoleStageFacade::borrowItems(const LevelRef& level) {
    return m_console.borrowItems(level);
}

bool ConsoleStageFacade::borrowVoices(const LevelRef& from) {
    WorldData data;
    if (!data.load(m_session.services().unpackedRoot / from.worldDataFile())) {
        return false;
    }
    const LevelInfo* level = data.level(from.name);
    return level != nullptr &&
           m_console.borrowOpponentSounds(*level, data.audio(level->audioIndex));
}

bool ConsoleStageFacade::loadLayout(const LevelRef& from, WorldLayout& layout) const {
    return layout.load(m_session.services().unpackedRoot / from.directory);
}

bool ConsoleStageFacade::spawnRoom() const {
    return m_play == PlayOutputJournal::ConsolePlay::Offline ||
           m_session.consoleSpawns() < kMaximumConsoleSpawns;
}

void ConsoleStageFacade::countSpawn() {
    m_session.countSpawn();
}

Enemies& ConsoleStageFacade::enemies() {
    return m_combat.opponents().enemies();
}

Critters& ConsoleStageFacade::critters() {
    return m_combat.opponents().critters();
}

Generators& ConsoleStageFacade::generators() {
    return m_combat.opponents().generators();
}

std::vector<EnemyView> ConsoleStageFacade::opponentViews() const {
    return m_combat.opponents().views(m_party.simulation());
}

std::string ConsoleStageFacade::apply(const ConsoleAction& action) {
    if (!(m_play == PlayOutputJournal::ConsolePlay::Shared ? action.valid() : action.admitted()) ||
        !m_session.isOpen() || m_session.world() == nullptr || m_session.device() == nullptr) {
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
    if (m_session.consoleTravel() || m_session.leaving()) {
        return "The party is already on its way.";
    }
    const SharedConsoleVerb* verb = sharedConsoleVerb(words.front());
    if (verb == nullptr) {
        return "Unknown shared console command.";
    }
    return verb->apply(*this, player, arguments);
}
}
