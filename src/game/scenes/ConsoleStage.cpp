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
ConsoleCheats ConsoleStage::cheats(s32 seat) const {
    return m_session.cheats(seat);
}

void ConsoleStage::setCheats(s32 seat, const ConsoleCheats& cheats) {
    m_combat.setCheats(seat, cheats);
}

CharacterSave& ConsoleStage::save(s32 seat) {
    CharacterSave* live = m_party.liveSave(seat);
    GDL_VERIFY(live != nullptr, "A console action's seat is found in the party before it runs");
    return *live;
}

const PlayerActor* ConsoleStage::actor(s32 seat) const {
    return m_party.actor(seat);
}

std::optional<s32> ConsoleStage::fittingAward(const CharacterSave& save, s32 amount) const {
    return PartyRecords::fittingAward(m_session.world->level(), save, amount);
}

std::vector<const CharacterSave*> ConsoleStage::comboPartners(s32 seat) const {
    std::vector<const CharacterSave*> partners;
    for (const PlayerRuntime& runtime : m_party.players) {
        if (runtime.actor.player() != seat || !runtime.combo.active()) {
            continue;
        }
        const s32 partner = runtime.combo.partner;
        if (partner >= 0 && static_cast<usize>(partner) < m_party.players.size()) {
            partners.push_back(&m_party.players[static_cast<usize>(partner)].actor.save());
        }
    }
    return partners;
}

void ConsoleStage::awardExperience(s32 seat, s32 amount) {
    m_party.awardExperience(seat, amount, false);
}

void ConsoleStage::restat(s32 seat) {
    m_party.restat(seat);
}

std::vector<CharacterSave*> ConsoleStage::presentSaves() {
    std::vector<CharacterSave*> saves;
    for (PlayerRuntime& runtime : m_party.players) {
        if (!runtime.departed) {
            saves.push_back(&runtime.actor.save());
        }
    }
    return saves;
}

s32 ConsoleStage::killEveryone() {
    s32 fallen = 0;
    for (s32 seat = 0; seat < PlaySessionState::kPlayerCount; ++seat) {
        fallen += m_encounter.kill(seat) ? 1 : 0;
    }
    return fallen;
}

bool ConsoleStage::relocate(const Vec3& position) {
    return m_cameras.relocate(position);
}

void ConsoleStage::requestTravel(const ConsoleTravelRequest& request, s32 seat) {
    auto& sim = m_session.sim;
    sim.consoleTravel = request;
    sim.destination = request.destination;
    sim.secretTravel = request.destination.isSecret();
    if (sim.secretTravel) {
        if (const PlayerActor* owner = m_party.actor(seat)) {
            sim.secretReturnPosition = owner->position();
        }
    }
}

bool ConsoleStage::isTower() const {
    return m_session.world->isTower();
}

const LevelRef& ConsoleStage::level() const {
    return m_session.world->ref();
}

std::optional<LevelRef> ConsoleStage::levelNamed(std::string_view name) const {
    if (name == "TOWER") {
        return LevelRef::tower();
    }
    const LevelCatalog* levels = m_session.services->levels;
    return levels != nullptr ? levels->byName(name) : std::nullopt;
}

const WorldCollision& ConsoleStage::collision() const {
    return m_session.world->collision();
}

RenderDevice& ConsoleStage::device() {
    return *m_session.device;
}

bool ConsoleStage::placeItem(std::string_view name, const Vec3& position) {
    return m_session.world->placeItem(*m_session.device, name, position);
}

bool ConsoleStage::spawnObject(const LevelRef& level, std::string_view name, const Vec3& position,
                               f32 yaw) {
    return m_console.spawnObject(level, name, position, yaw);
}

ItemArchive* ConsoleStage::borrowItems(const LevelRef& level) {
    return m_console.borrowItems(level);
}

bool ConsoleStage::borrowVoices(const LevelRef& from) {
    WorldData data;
    if (!data.load(m_session.services->unpackedRoot / from.worldDataFile())) {
        return false;
    }
    const LevelInfo* level = data.level(from.name);
    return level != nullptr &&
           m_console.borrowOpponentSounds(*level, data.audio(level->audioIndex));
}

bool ConsoleStage::loadLayout(const LevelRef& from, WorldLayout& layout) const {
    return layout.load(m_session.services->unpackedRoot / from.directory);
}

bool ConsoleStage::spawnRoom() const {
    return m_play == PlayOutputMediator::ConsolePlay::Offline ||
           m_session.sim.consoleSpawns < kMaximumConsoleSpawns;
}

void ConsoleStage::countSpawn() {
    ++m_session.sim.consoleSpawns;
}

Enemies& ConsoleStage::enemies() {
    return m_combat.opponents.enemies();
}

Critters& ConsoleStage::critters() {
    return m_combat.opponents.critters();
}

Generators& ConsoleStage::generators() {
    return m_combat.opponents.generators();
}

std::vector<EnemyView> ConsoleStage::opponentViews() const {
    return m_combat.opponents.views(m_party.players);
}

std::string ConsoleStage::apply(const ConsoleAction& action) {
    if (!(m_play == PlayOutputMediator::ConsolePlay::Shared ? action.valid() : action.admitted()) ||
        !m_session.open || m_session.world == nullptr || m_session.device == nullptr) {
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
    if (m_session.sim.consoleTravel || m_session.sim.leaving) {
        return "The party is already on its way.";
    }
    const SharedConsoleVerb* verb = sharedConsoleVerb(words.front());
    if (verb == nullptr) {
        return "Unknown shared console command.";
    }
    return verb->apply(*this, player, arguments);
}
}
