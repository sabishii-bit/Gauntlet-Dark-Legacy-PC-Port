#include "game/characters/LFSave.h"

#include <bit>
#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/core/Error.h"
#include "engine/core/Log.h"
#include "engine/io/File.h"

#include "game/characters/CharacterSave.h"
#include "game/characters/NameCheats.h"
#include "game/config/LFJson.h"

namespace gdl::game {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
constexpr u16 kRewards = (1U << (kClassCount - kStartingClassCount)) - 1;
constexpr usize kSlotBytes = usize{16} * 1024 * 1024;

bool validKey(std::string_view key) {
    return key.size() == 73 && key[36] == '.' && lf::validId(key.substr(0, 36)) &&
           lf::validId(key.substr(37)) && key.substr(0, 36) != key.substr(37);
}

Json checked(std::string_view bytes) {
    auto tree = lf::document({std::bit_cast<const u8*>(bytes.data()), bytes.size()});
    if (!tree || tree->value("version", 1) != 1) {
        throw FormatError("Invalid or unsupported character record");
    }
    if (tree->contains("lfCampaigns")) {
        const auto& records = tree->at("lfCampaigns");
        if (!records.is_object()) {
            throw FormatError("Invalid campaign history");
        }
        for (const auto& [key, value] : records.items()) {
            if (!validKey(key) || !value.is_object() || value.size() != 4 ||
                value.at("version") != 1 || !value.at("state").is_object() ||
                !value.at("sumner").is_boolean() || !value.at("completed").is_array() ||
                value.at("completed").size() != kClassCount ||
                value.at("state").at("name") != tree->at("name")) {
                throw FormatError("Foreign or unsupported campaign history");
            }
        }
    }
    return std::move(*tree);
}

std::string readBounded(const fs::path& file) {
    if (!fs::is_regular_file(fs::symlink_status(file)) || fs::hard_link_count(file) != 1 ||
        fs::file_size(file) > kSlotBytes) {
        throw FormatError("Not a private character record");
    }
    return readTextFile(file);
}

// Generic persistent lessons from HelpMessages::kSpecs. Realm finds, announcements,
// class calls with session lifetime, and unknown IDs belong to their own records.
bool tutorial(s32 id) {
    return (id >= 0 && id <= 9) || id == 11 || (id >= 14 && id <= 18) ||
           (id >= 20 && id <= 23) || id == 27 || id == 28 || id == 32 || id == 33 ||
           (id >= 35 && id <= 45) || (id >= 47 && id <= 49) ||
           (id >= 51 && id <= 54) || (id >= 81 && id <= 84) ||
           (id >= 86 && id <= 89) || (id >= 91 && id <= 92) || id == 94 || id == 95 ||
           (id >= 98 && id <= 100) || (id >= 102 && id <= 111) || id == 125 ||
           (id >= 128 && id <= 133) || (id >= 135 && id <= 137) || (id >= 139 && id <= 150);
}

void teach(std::vector<s32>& target, const std::vector<s32>& source) {
    for (const auto id : source) {
        if (tutorial(id)) {
            const auto at = std::ranges::lower_bound(target, id);
            if (at == target.end() || *at != id) {
                target.insert(at, id);
            }
        }
    }
}

void share(CharacterSave& local, const CharacterSave& stock) {
    local.name = stock.name;
    local.autoAttack = stock.autoAttack;
    local.moviesSeen = stock.moviesSeen;
    local.levelTotal = stock.levelTotal;
    teach(local.helpSeen, stock.helpSeen);
    for (usize i = 0; i < local.classes.size(); ++i) {
        auto& to = local.classes[i];
        const auto& from = stock.classes[i];
        to.experience = from.experience;
        to.promotedLevel = from.promotedLevel;
        to.lifetime = from.lifetime;
    }
}

CharacterSave project(const Json& root, const std::string& key) {
    if (key.empty()) {
        return CharacterSave::fromJson(root.dump());
    }
    const CharacterSave stock = CharacterSave::fromJson(root.dump(), key);
    CharacterSave active;
    active.campaign.key = key;
    active.character = stock.character;
    active.color = stock.color;
    if (root.contains("lfCampaigns") && root.at("lfCampaigns").contains(key)) {
        const auto& entry = root.at("lfCampaigns").at(key);
        const auto& state = entry.at("state");
        active = CharacterSave::fromJson(state.dump(), key);
        if (Json::parse(active.toJson()) != state) {
            throw FormatError("Lossy or unsupported active campaign state");
        }
        active.campaign.resumed = true;
        active.campaign.sumnerStarted = entry.at("sumner").get<bool>();
        for (usize i = 0; i < kClassCount; ++i) {
            auto& list = active.campaign.completed[i];
            list = entry.at("completed").at(i).get<std::vector<std::string>>();
            if (!std::ranges::is_sorted(list) ||
                std::adjacent_find(list.begin(), list.end()) != list.end() ||
                !std::ranges::all_of(list, lf::validId)) {
                throw FormatError("Invalid campaign completion record");
            }
        }
    }
    share(active, stock);
    if (active.name == "SUM224") {
        applyNameCheats(active);
    } else if (active.character == kSumnerClass) {
        active.selectClass(kSumnerClass);
    }
    restoreNameForm(active);
    return active;
}

void preserve(const Json& previous, const Json& updated) {
    if (previous.is_array()) {
        for (usize i = 0; i < previous.size(); ++i) {
            if (previous[i].is_structured()) {
                if (!updated.is_array() || i >= updated.size()) {
                    throw FormatError("Cannot remove an unverified nested save record");
                }
                preserve(previous[i], updated[i]);
            }
        }
        return;
    }
    if (!previous.is_object()) {
        return;
    }
    for (const auto& [key, value] : previous.items()) {
        if (!updated.contains(key)) {
            throw FormatError("Cannot erase an unknown save field");
        }
        preserve(value, updated.at(key));
    }
}
}

void SaveSlots::selectCampaign(std::string key) {
    if (!key.empty() && !validKey(key)) {
        throw FormatError("Invalid save identity");
    }
    if (key != m_campaign) {
        *this = SaveSlots{};
        m_campaign = std::move(key);
    }
}

std::string SaveSlots::label(usize index) const {
    const auto& info = slot(index);
    if (m_campaign.empty()) {
        return info.name;
    }
    return info.name + (info.resumed ? " - RESUME" : " - NEW");
}

bool SaveSlots::canSave(usize index, std::optional<usize> source) const {
    const auto& info = slot(index);
    if (info.occupied && !info.exists) {
        return false;
    }
    // Avoid merging two unrelated characters with the same display name.
    return m_campaign.empty() || (source ? index == *source : !info.occupied);
}

void SaveSlots::begin(CharacterSave& save) const {
    if (!m_campaign.empty() && save.campaign.key.empty()) {
        save.campaign.key = m_campaign;
    }
}

namespace lf {
CharacterSave loadSlot(const fs::path& file, const std::string& key) {
    const auto bytes = readBounded(file);
    return project(checked(bytes), key);
}

void storeSlot(const fs::path& file, const CharacterSave& save) {
    const auto& key = save.campaign.key;
    const bool present = fs::exists(fs::symlink_status(file));
    const auto old = present ? readBounded(file) : std::string{};
    const auto previous = present ? checked(old) : Json::object();
    // The file may have changed since the player confirmed the overwrite.
    if (present) {
        (void)project(previous, key);
    }
    if (key.empty() && !previous.contains("lfCampaigns")) {
        replaceTextFile(file, save.toJson());
        return;
    }
    Json next = Json::parse(save.toJson());
    if (present && previous.at("name") != save.name) {
        throw FormatError("Choose a free slot or the matching character");
    }
    if (key.empty()) {
        next["lfCampaigns"] = previous.at("lfCampaigns");
        auto stock = previous;
        stock.erase("lfCampaigns");
        preserve(stock, Json::parse(CharacterSave::fromJson(old).toJson()));
    } else {
        // Match the stock loader's appearance cap after a saved XP drain.
        for (s32 i = 0; i < kClassCount; ++i) {
            const auto& progress = save.classes[static_cast<usize>(i)];
            next["classes"][std::string(classCode(i))]["promotedLevel"] =
                std::min(progress.appearanceLevel(), experienceLevel(progress.experience));
        }
        CharacterSave stock;
        stock.name = save.name;
        stock.color = save.color;
        if (save.character < kStartingClassCount) {
            stock.character = save.character;
        }
        Json merged = present ? previous : Json::parse(stock.toJson());
        if (present) {
            stock = CharacterSave::fromJson(old, key);
        }
        if (present) {
            preserve(previous.at("classes"), Json::parse(stock.toJson()).at("classes"));
        }
        teach(stock.helpSeen, save.helpSeen);
        merged["helpSeen"] = stock.helpSeen;
        merged["autoAttack"] = save.autoAttack;
        for (s32 i = 0; i < kClassCount; ++i) {
            const std::string code(classCode(i));
            for (const auto* field : {"experience", "promotedLevel", "lifetime"}) {
                merged["classes"][code][field] = next.at("classes").at(code).at(field);
            }
        }
        merged["lfCampaigns"][key] = Json{{"version", 1}, {"state", std::move(next)},
                                          {"sumner", save.campaign.sumnerStarted},
                                          {"completed", save.campaign.completed}};
        next = std::move(merged);
    }
    const auto encoded = next.dump(2) + "\n";
    if (encoded.size() > kSlotBytes) {
        throw FormatError("Campaign save exceeds the slot budget");
    }
    const auto validated = checked(encoded);
    (void)project(validated, key);
    if (present) {
        auto backup = file;
        backup += ".lf-backup";
        if (fs::exists(fs::symlink_status(backup))) {
            (void)readBounded(backup);
        }
        replaceTextFile(backup, old);
        if (readBounded(backup) != old || readBounded(file) != old) {
            throw FormatError("Character changed while saving");
        }
    }
    replaceTextFile(file, encoded);
}

bool mergeRoster(const fs::path& directory, const std::string& key, u16 reward, u16& visible) {
    const auto readMask = [](const fs::path& file) -> u16 {
        if (!fs::exists(fs::symlink_status(file))) {
            return 0;
        }
        const auto doc = checked(readBounded(file));
        if (doc.size() != 2 || doc.at("version") != 1 ||
            !doc.at("classUnlock").is_number_unsigned() ||
            doc.at("classUnlock").get<u64>() > kRewards) {
            throw FormatError("Unsupported class roster");
        }
        return doc.at("classUnlock").get<u16>();
    };
    try {
        const auto file = directory / ("lf-" + key + ".json");
        const u16 stock = readMask(directory / "unlocks.json");
        const u16 previous = readMask(file);
        const u16 earned = previous | (reward & kRewards);
        if (earned != previous) {
            replaceTextFile(file, Json{{"version", 1}, {"classUnlock", earned}}.dump(2));
        }
        visible |= stock | earned;
        return true;
    } catch (const std::exception& e) {
        log::warn("Cannot read or save campaign roster: {}", e.what());
        return false;
    }
}
}
}
