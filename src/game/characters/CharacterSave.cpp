#include "game/characters/CharacterSave.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <format>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/core/Assert.h"
#include "engine/core/Error.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "game/characters/LFSave.h"
#include "game/characters/NameCheats.h"
#include "game/characters/Vitality.h"

namespace gdl::game {

namespace {

using Json = nlohmann::json;

constexpr s32 kSaveFormatVersion = 1;
constexpr u16 kClassUnlockMask = (1U << (kClassCount - kStartingClassCount)) - 1;

void prepareSumner(CharacterSave& save) {
    const bool custom = !save.campaign.key.empty();
    if (save.character != kSumnerClass ||
        (custom ? save.campaign.sumnerStarted : save.experience() >= levelExperience(kMaxLevel))) {
        return;
    }
    // player_get_from_save (8007A7A4) starts Sumner at level 99, with the keys,
    // potions and installed relics already granted. Do not refill an established
    // port character when its save is decoded for a shop or online handoff.
    auto& progress = save.progress();
    progress.experience = levelExperience(kMaxLevel);
    progress.promotedLevel = kMaxLevel;
    progress.health = mostHealth(kMaxLevel);
    save.gold = progress.gold = 5000;
    progress.inventory.keys = Inventory::kMostKeys;
    progress.inventory.potions.clear();
    for (s32 potion = 0; potion < Inventory::kMostPotions; ++potion) {
        progress.inventory.potions.push_back(potion % kColorCount);
    }
    if (custom) {
        progress.health = kStartingHealth;
        save.campaign.sumnerStarted = true;
        return;
    }
    progress.relics.runes = Relics::kAllRunes;
    progress.relics.shards = Relics::kAllShards;
}

/** What is carried; only the powerup slots that hold something are written. */
Json inventoryJson(const Inventory& inventory) {
    Json powerups = Json::array();
    for (const PowerupSlot& slot : inventory.powerups) {
        if (slot.held()) {
            powerups.push_back(Json{{"kind", slot.kind},
                                    {"flags", slot.flags},
                                    {"strength", slot.strength},
                                    {"charge", slot.charge},
                                    {"on", slot.on}});
        }
    }
    return Json{{"keys", inventory.keys}, {"potions", inventory.potions}, {"powerups", powerups}};
}

Inventory inventoryFromJson(const Json& object) {
    Inventory inventory;
    inventory.keys = std::clamp(object.value("keys", 0), 0, Inventory::kMostKeys);
    inventory.potions = object.value("potions", std::vector<s32>{});
    inventory.potions.resize(
        std::min(inventory.potions.size(), static_cast<usize>(Inventory::kMostPotions)));
    usize slot = 0;
    for (const Json& entry : object.value("powerups", Json::array())) {
        if (slot >= inventory.powerups.size()) {
            break;
        }
        inventory.powerups[slot++] = PowerupSlot{
            entry.value("strength", 0.0f), entry.value("kind", 0), entry.value("charge", 0.0f),
            entry.value("flags", 0U), entry.value("on", true)};
    }
    return inventory;
}

Json relicsJson(const Relics& relics) {
    return Json{{"runes", relics.runes},
                {"legends", relics.legends},
                {"shards", relics.shards},
                {"pendingRunes", relics.pendingRunes},
                {"pendingShards", relics.pendingShards},
                {"pendingCeremonies", relics.pendingCeremonies},
                {"gargoylePieces", relics.gargoylePieces}};
}

Relics relicsFromJson(const Json& object) {
    Relics relics;
    relics.runes = static_cast<u16>(object.value("runes", 0U));
    relics.legends = static_cast<u16>(object.value("legends", 0U));
    relics.shards = static_cast<u16>(object.value("shards", 0U));
    // Older saves already banked their collection. Only explicit pending bits
    // replay a ceremony, including a return interrupted by saving and quitting.
    relics.pendingRunes = static_cast<u16>(object.value("pendingRunes", 0U) & relics.runes);
    relics.pendingShards = static_cast<u16>(object.value("pendingShards", 0U) & relics.shards);
    relics.pendingCeremonies =
        static_cast<u16>(object.value("pendingCeremonies", 0U) & Relics::kTowerCeremonyMask);
    const auto pieces = object.value("gargoylePieces", std::vector<s32>{});
    for (usize kind = 0; kind < relics.gargoylePieces.size() && kind < pieces.size(); ++kind) {
        relics.gargoylePieces[kind] = pieces[kind];
    }
    return relics;
}

Json levelsJson(const LevelRecord& levels) {
    return Json{{"beaten", levels.beaten},
                {"runeLevels", levels.runeLevels},
                {"legendLevels", levels.legendLevels},
                {"bossDeaths", levels.bossDeaths}};
}

/** Reads a pair of pass masks: the first time, and the second. */
std::array<u16, LevelRecord::kPasses> passesFromJson(const Json& object, std::string_view key) {
    std::array<u16, LevelRecord::kPasses> passes{};
    const auto values = object.value(key, std::vector<u32>{});
    for (usize i = 0; i < passes.size() && i < values.size(); ++i) {
        passes[i] = static_cast<u16>(values[i]);
    }
    return passes;
}

/** A save from before the record loads as nothing beaten and no boss died on. */
LevelRecord levelsFromJson(const Json& object) {
    LevelRecord levels;
    const auto beaten = object.value("beaten", std::vector<u32>{});
    for (usize realm = 0; realm < levels.beaten.size() && realm < beaten.size(); ++realm) {
        levels.beaten[realm] = static_cast<u8>(beaten[realm]);
    }
    levels.runeLevels = passesFromJson(object, "runeLevels");
    levels.legendLevels = passesFromJson(object, "legendLevels");
    levels.bossDeaths = passesFromJson(object, "bossDeaths");
    return levels;
}

Json legendsJson(const LegendsProgress& progress) {
    if (!progress.valid()) {
        throw FormatError("character save: invalid Legends progress");
    }
    Json result{{"runestones", progress.runestones},
                {"shards", progress.shards},
                {"obelisks", progress.obelisks},
                {"legendItems", progress.legendItems},
                {"completedMaps", progress.completedMaps}};
    if (std::ranges::any_of(progress.coins, [](u8 count) { return count != 0; })) {
        result["coins"] = progress.coins;
    }
    return result;
}

LegendsProgress legendsFromJson(const Json& object) {
    if (!object.is_object()) {
        throw FormatError("character save: Legends progress must be an object");
    }
    const auto mask = [&](std::string_view field) -> u64 {
        const auto found = object.find(field);
        if (found == object.end()) {
            return 0;
        }
        if (found->is_number_unsigned()) {
            return found->get<u64>();
        }
        if (found->is_number_integer() && found->get<s64>() >= 0) {
            return static_cast<u64>(found->get<s64>());
        }
        throw FormatError("character save: invalid Legends collectible mask");
    };
    LegendsProgress progress;
    progress.runestones = mask("runestones");
    progress.shards = mask("shards");
    progress.obelisks = mask("obelisks");
    progress.legendItems = mask("legendItems");
    if (const auto found = object.find("completedMaps"); found != object.end()) {
        if (!found->is_array() || found->size() > LegendsProgress::kMaxCompletedMaps) {
            throw FormatError("character save: invalid Legends completed-map collection");
        }
        for (const auto& name : *found) {
            if (!name.is_string() ||
                name.get_ref<const std::string&>().size() > LegendsProgress::kMaxMapName) {
                throw FormatError("character save: invalid Legends map identity");
            }
            progress.completedMaps.push_back(name.get<std::string>());
        }
    }
    if (const auto found = object.find("coins"); found != object.end()) {
        if (!found->is_array() || found->size() > progress.coins.size()) {
            throw FormatError("character save: invalid Legends coin counts");
        }
        for (usize i = 0; i < found->size(); ++i) {
            const auto& count = (*found)[i];
            if (!count.is_number_integer()) {
                throw FormatError("character save: invalid Legends coin count");
            }
            progress.coins[i] = LegendsProgress::clampCoins(count.get<s64>());
        }
    }
    if (!progress.valid()) {
        throw FormatError("character save: Legends map identities must be canonical and unique");
    }
    return progress;
}

Json progressJson(const ClassProgress& progress) {
    return Json{
        {"experience", progress.experience},
        {"gold", progress.gold},
        {"promotedLevel", progress.appearanceLevel()},
        {"health", progress.health},
        {"fightAdd", progress.fightAdd},
        {"armorAdd", progress.armorAdd},
        {"magicAdd", progress.magicAdd},
        {"speedAdd", progress.speedAdd},
        {"crystals", progress.crystals},
        {"unlocked", progress.unlocked},
        {"lifetime",
         {{"enemiesKilled", progress.lifetime.enemiesKilled},
          {"generatorsDestroyed", progress.lifetime.generatorsDestroyed},
          {"goldFound", progress.lifetime.goldFound},
          {"playSeconds", progress.lifetime.playSeconds},
          {"bestStreak", progress.lifetime.bestStreak}}},
        {"inventory", inventoryJson(progress.inventory)},
        {"relics", relicsJson(progress.relics)},
        {"levels", levelsJson(progress.levels)},
        {"legends",
         {{"n64", legendsJson(progress.legendsProgress(LegendsPlatform::N64))},
          {"dreamcast", legendsJson(progress.legendsProgress(LegendsPlatform::Dreamcast))}}}};
}

ClassProgress progressFromJson(const Json& object) {
    ClassProgress progress;
    progress.experience = object.value("experience", 0);
    progress.gold = object.value("gold", 0);
    progress.promotedLevel =
        std::clamp(object.value("promotedLevel", experienceLevel(progress.experience)), 1,
                   experienceLevel(progress.experience));
    progress.health = object.value("health", 0);
    limitHealth(progress);
    progress.fightAdd = object.value("fightAdd", 0.0f);
    progress.armorAdd = object.value("armorAdd", 0.0f);
    progress.magicAdd = object.value("magicAdd", 0.0f);
    progress.speedAdd = object.value("speedAdd", 0.0f);
    progress.unlocked = object.value("unlocked", 0U);
    const auto totals = object.value("lifetime", Json::object());
    progress.lifetime = {std::max(0, totals.value("enemiesKilled", 0)),
                         std::max(0, totals.value("generatorsDestroyed", 0)),
                         std::max(0, totals.value("goldFound", 0)),
                         std::max(0.0, totals.value("playSeconds", 0.0)),
                         std::max(0, totals.value("bestStreak", 0))};
    if (!std::isfinite(progress.lifetime.playSeconds) || progress.lifetime.playSeconds > 1e12) {
        throw FormatError("character save: invalid lifetime playtime");
    }
    if (object.contains("inventory")) {
        progress.inventory = inventoryFromJson(object.at("inventory"));
    }
    if (object.contains("relics")) {
        progress.relics = relicsFromJson(object.at("relics"));
    }
    if (object.contains("levels")) {
        progress.levels = levelsFromJson(object.at("levels"));
    }
    if (const auto found = object.find("legends"); found != object.end()) {
        if (!found->is_object()) {
            throw FormatError("character save: Legends campaigns must be an object");
        }
        for (const auto& [name, platform] : {std::pair{"n64", LegendsPlatform::N64},
                                             std::pair{"dreamcast", LegendsPlatform::Dreamcast}}) {
            if (found->contains(name)) {
                progress.legendsProgress(platform) = legendsFromJson(found->at(name));
            }
        }
    }
    const auto crystals = object.value("crystals", std::vector<s32>{});
    for (usize realm = 0; realm < progress.crystals.size() && realm < crystals.size(); ++realm) {
        progress.crystals[realm] = crystals[realm];
    }
    return progress;
}

} // namespace

void CharacterSave::selectClass(s32 next) {
    GDL_VERIFY(next >= 0 && next < kClassCount, "Selected class must be in range");
    if (next == character) {
        prepareSumner(*this);
        return;
    }
    progress().gold = gold;
    character = next;
    gold = progress().gold;
    prepareSumner(*this);
}

std::string CharacterSave::toJson() const {
    Json root;
    root["version"] = kSaveFormatVersion;
    root["name"] = name;
    root["character"] = character;
    root["color"] = color;
    root["classUnlock"] = classUnlock;
    root["gold"] = gold;
    root["autoAttack"] = autoAttack;
    root["helpSeen"] = helpSeen;
    root["moviesSeen"] = moviesSeen;
    root["gatewaysAnnounced"] = gatewaysAnnounced;
    root["levelTotal"] = levelTotal;
    Json progress = Json::object();
    for (s32 i = 0; i < kClassCount; ++i) {
        Json entry = progressJson(classes[static_cast<usize>(i)]);
        if (i == character) {
            entry["gold"] = gold;
        }
        progress[std::string(classCode(i))] = std::move(entry);
    }
    root["classes"] = progress;
    return root.dump(2) + "\n";
}

CharacterSave CharacterSave::fromJson(std::string_view text, std::string_view campaign) {
    Json root;
    try {
        root = Json::parse(text, nullptr, true, true);
    } catch (const std::exception& e) {
        throw FormatError(std::string("character save: ") + e.what());
    }
    if (!root.is_object() || !root.contains("name") || !root.contains("character")) {
        throw FormatError("character save: not a character");
    }
    CharacterSave save;
    save.campaign.key = campaign;
    save.name = root.at("name").get<std::string>();
    save.character = root.at("character").get<s32>();
    save.color = root.value("color", 0);
    save.classUnlock = static_cast<u16>(root.value("classUnlock", 0));
    save.gold = root.value("gold", 0);
    save.autoAttack = root.value("autoAttack", save.autoAttack);
    save.helpSeen = root.value("helpSeen", std::vector<s32>{});
    save.moviesSeen = root.value("moviesSeen", std::vector<std::string>{});
    // A save from before the record has not been told.
    save.gatewaysAnnounced = root.value("gatewaysAnnounced", false);
    std::ranges::sort(save.helpSeen);
    save.levelTotal = root.value("levelTotal", 0);
    if (save.character < 0 || save.character >= kClassCount || save.color < 0 ||
        save.color >= kColorCount || save.name.size() > kCharacterNameLength) {
        throw FormatError("character save: values out of range");
    }
    if (root.contains("classes")) {
        const Json& progress = root.at("classes");
        for (s32 i = 0; i < kClassCount; ++i) {
            const std::string code(classCode(i));
            if (progress.contains(code)) {
                save.classes[static_cast<usize>(i)] = progressFromJson(progress.at(code));
            }
        }
    }
    // The top-level wallet remains authoritative for the selected class, including
    // legacy saves that never recorded balances for the other classes.
    save.progress().gold = save.gold;
    if (!campaign.empty()) {
        return save; // Campaign initialization happens after overlaying the shared class fields.
    }
    if (save.name == "SUM224" && save.character == baseClassOf(kSumnerClass)) {
        applyNameCheats(save);
    } else {
        prepareSumner(save);
    }
    restoreNameForm(save);
    return save;
}

bool SaveSlots::open(const std::filesystem::path& directory, usize count) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        log::warn("Saves: cannot create {}: {}", paths::utf8(directory), error.message());
        m_directory.clear();
        m_slots.clear();
        m_read.clear();
        return false;
    }
    if (directory != m_directory) {
        m_read.clear();
    }
    // What is unlocked is read again from the directory: a reward or a lock written by
    // another instance (the game's, the select screen's) is seen on the next open.
    m_classUnlocks = 0;
    m_directory = directory;
    m_slots.assign(count, SaveSlotInfo{});
    refresh();
    return true;
}

bool SaveSlots::lockClasses(u16 mask) {
    if (!m_campaign.empty()) {
        return false;
    }
    m_classUnlocks &= static_cast<u16>(~mask);
    if (!opened()) {
        return false;
    }
    bool written = true;
    for (usize i = 0; i < m_slots.size(); ++i) {
        if (!m_slots[i].exists) {
            continue;
        }
        const std::filesystem::path file = path(i);
        try {
            CharacterSave save = lf::loadSlot(file, {});
            if ((save.classUnlock & mask) != 0) {
                save.classUnlock &= static_cast<u16>(~mask);
                lf::storeSlot(file, save);
                m_read[i] = ReadFile{};
            }
        } catch (const std::exception& e) {
            log::warn("Saves: {}: {}", paths::utf8(file), e.what());
            written = false;
        }
    }
    const auto file = m_directory / "unlocks.json";
    try {
        replaceTextFile(file, Json{{"version", 1}, {"classUnlock", m_classUnlocks}}.dump(2));
    } catch (const std::exception& e) {
        log::warn("Unlocks: {}: {}", paths::utf8(file), e.what());
        written = false;
    }
    return written;
}

std::filesystem::path SaveSlots::path(usize index) const {
    return m_directory / std::format("slot{}.json", index + 1);
}

void SaveSlots::refresh() {
    u16 imported = 0;
    m_read.resize(m_slots.size());
    for (usize i = 0; i < m_slots.size(); ++i) {
        SaveSlotInfo& info = m_slots[i];
        ReadFile& read = m_read[i];
        info = SaveSlotInfo{};
        const std::filesystem::path file = path(i);
        std::error_code error;
        const bool exists = std::filesystem::exists(file, error);
        if (!exists && !error) {
            read = ReadFile{};
            continue;
        }
        // Taken before the file is read, so a change made while it is read is seen next time.
        std::error_code unstamped;
        const auto written = std::filesystem::last_write_time(file, unstamped);
        std::uintmax_t size = 0;
        if (!unstamped) {
            size = std::filesystem::file_size(file, unstamped);
        }
        if (!unstamped && read.info.occupied && read.written == written && read.size == size) {
            info = read.info;
            imported |= read.classUnlock;
            continue;
        }
        read = ReadFile{};
        info.occupied = true;
        bool kept = !unstamped; // what was read stands until the file's time or size changes
        try {
            const CharacterSave save = lf::loadSlot(file, m_campaign);
            info.resumed = save.campaign.resumed;
            info.exists = true;
            info.name = save.name;
            info.character = save.character;
            info.color = save.color;
            read.classUnlock = save.classUnlock;
            imported |= save.classUnlock;
        } catch (const FileError& e) {
            // Not opened or not read through, as when another program holds the file: the next
            // refresh tries again.
            log::warn("Saves: {}: {}", paths::utf8(file), e.what());
            kept = false;
        } catch (const std::exception& e) {
            log::warn("Saves: {}: {}", paths::utf8(file), e.what());
        }
        if (kept) {
            read.written = written;
            read.size = size;
            read.info = info;
        }
    }
    unlockClasses(imported);
}

bool SaveSlots::unlockClasses(u16 mask) {
    if (!m_campaign.empty()) {
        return opened() && lf::mergeRoster(m_directory, m_campaign, mask, m_classUnlocks);
    }
    m_classUnlocks |= mask & kClassUnlockMask;
    if (!opened()) {
        return false;
    }
    const auto file = m_directory / "unlocks.json";
    try {
        u16 stored = 0;
        if (std::filesystem::exists(file)) {
            const auto root = Json::parse(readTextFile(file));
            if (!root.is_object() || root.value("version", 0) != 1 ||
                !root.contains("classUnlock") || !root.at("classUnlock").is_number_integer()) {
                throw FormatError("unsupported unlock profile");
            }
            const auto value = root.at("classUnlock").get<s64>();
            if (value < 0 || value > kClassUnlockMask) {
                throw FormatError("invalid class unlock mask");
            }
            stored = static_cast<u16>(value);
        }
        // Character selection and live gameplay own separate SaveSlots instances.
        // Re-read before writing so an older instance cannot discard another's reward.
        m_classUnlocks |= stored;
        if (m_classUnlocks != stored) {
            replaceTextFile(file, Json{{"version", 1}, {"classUnlock", m_classUnlocks}}.dump(2));
        }
        return true;
    } catch (const std::exception& e) {
        // Retain earned bits in memory, but never replace corrupt or newer-format data.
        log::warn("Unlocks: {}: {}", paths::utf8(file), e.what());
        return false;
    }
}

bool SaveSlots::anySaved() const {
    return std::ranges::any_of(m_slots, [](const SaveSlotInfo& info) { return info.exists; });
}

std::optional<CharacterSave> SaveSlots::load(usize index) const {
    if (index >= m_slots.size() || !m_slots[index].exists) {
        return std::nullopt;
    }
    try {
        return lf::loadSlot(path(index), m_campaign);
    } catch (const std::exception& e) {
        log::warn("Saves: {}: {}", paths::utf8(path(index)), e.what());
        return std::nullopt;
    }
}

bool SaveSlots::write(usize index, const CharacterSave& save) {
    if (index >= m_slots.size()) {
        return false;
    }
    try {
        if (save.campaign.key != m_campaign) {
            return false;
        }
        lf::storeSlot(path(index), save);
    } catch (const std::exception& e) {
        log::warn("Saves: {}: {}", paths::utf8(path(index)), e.what());
        m_read[index] = ReadFile{};
        refresh();
        return false;
    }
    SaveSlotInfo& info = m_slots[index];
    info.exists = true;
    info.occupied = true;
    info.name = save.name;
    info.character = save.character;
    info.color = save.color;
    info.resumed = !m_campaign.empty();
    m_read[index] = ReadFile{}; // read again on the next refresh
    unlockClasses(save.classUnlock);
    return true;
}

} // namespace gdl::game
