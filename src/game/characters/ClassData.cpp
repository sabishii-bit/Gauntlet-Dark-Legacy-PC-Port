#include "game/characters/ClassData.h"

#include <exception>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/core/Error.h"
#include "engine/core/Log.h"
#include "engine/core/Strings.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "game/characters/NativeClassData.h"

namespace gdl::game {

namespace {

constexpr std::array<std::string_view, kClassCount> kClassCodes{
    "WAR", "VAL", "WIZ", "ARC", "DWF", "KNI", "SOR", "JES", "MIN",
    "FAL", "JAC", "TIG", "OGR", "UNI", "MED", "HYE", "SUM"};
constexpr std::array<std::string_view, kColorCount> kColorCodes{"YEL", "BLU", "RED", "GRE"};
constexpr std::array<Color, kColorCount> kPlayerColors{
    Color::rgba(255, 255, 128), Color::rgba(135, 206, 235), Color::rgba(255, 192, 224),
    Color::rgba(128, 255, 128)};
constexpr std::array<Color, kColorCount> kBoxTints{Color::rgba(240, 240, 0),
                                                   Color::rgba(60, 60, 240), Color::rgba(240, 0, 0),
                                                   Color::rgba(0, 200, 0)};
constexpr std::array<Color, kColorCount> kIdleBoxTints{
    Color::rgba(180, 180, 60), Color::rgba(60, 60, 210), Color::rgba(200, 80, 80),
    Color::rgba(60, 150, 60)};

using Json = nlohmann::json;

void readRange(const Json& object, const char* key, f32& low, f32& high) {
    if (!object.contains(key) || !object.at(key).is_array() || object.at(key).size() != 2) {
        throw FormatError(std::string("class data: missing range ") + key);
    }
    low = object.at(key).at(0).get<f32>();
    high = object.at(key).at(1).get<f32>();
}

ClassStats parseClassStats(std::string_view text) {
    const Json root = Json::parse(text, nullptr, true, true);
    ClassStats stats;
    readRange(root, "fight", stats.fightMin, stats.fightMax);
    readRange(root, "speed", stats.speedMin, stats.speedMax);
    readRange(root, "armor", stats.armorMin, stats.armorMax);
    readRange(root, "magic", stats.magicMin, stats.magicMax);
    stats.height = root.value("height", 0.0f);
    stats.width = root.value("width", 0.0f);
    stats.attentionY = root.value("attachY", 0.0f);
    stats.collisionY = root.value("collisionY", 0.0f);
    stats.powerupTime = root.value("powerupTime", 1.0f);
    stats.streakForward = root.value("streakForward", 0.0f);
    if (const auto offset = root.value("weaponOffset", std::vector<f32>{}); offset.size() == 3) {
        stats.weaponOffset = Vec3{offset[0], offset[1], offset[2]};
    }
    if (const auto offset = root.value("familiarOffset", std::vector<f32>{}); offset.size() == 3) {
        stats.familiarOffset = Vec3{offset[0], offset[1], offset[2]};
    }
    if (const auto offset = root.value("familiarShotOffset", std::vector<f32>{});
        offset.size() == 3) {
        stats.familiarShotOffset = Vec3{offset[0], offset[1], offset[2]};
    }
    const auto vec3 = [](const Json& object, const char* key) {
        const auto values = object.value(key, std::vector<f32>{});
        return values.size() == 3 ? Vec3{values[0], values[1], values[2]} : Vec3{0.0f};
    };
    const auto tiers = [&](const char* key, std::array<Vec3, ClassStats::kGlowTiers>& out) {
        const auto rows = root.value(key, std::vector<std::vector<f32>>{});
        for (usize tier = 0; tier < rows.size() && tier < out.size(); ++tier) {
            if (rows[tier].size() == 3) {
                out[tier] = Vec3{rows[tier][0], rows[tier][1], rows[tier][2]};
            }
        }
    };
    tiers("weaponGlowOffsets", stats.weaponGlowOffsets);
    tiers("weaponGlowScales", stats.weaponGlowScales);
    if (const auto moves = root.find("moves"); moves != root.end() && moves->is_object()) {
        stats.moves.turboAClose = moves->value("turboAClose", -1);
        stats.moves.turboALow = moves->value("turboALow", -1);
        stats.moves.turboAStep = moves->value("turboAStep", -1);
        stats.moves.turboA360 = moves->value("turboA360", -1);
        stats.moves.turboAThrow = moves->value("turboAThrow", -1);
        stats.moves.turboB = moves->value("turboB", -1);
        stats.moves.turboC1 = moves->value("turboC1", -1);
        stats.moves.turboC2 = moves->value("turboC2", -1);
        stats.moves.combo1 = moves->value("combo1", -1);
        stats.moves.comboHit = moves->value("comboHit", -1);
    }
    for (const Json& entry : root.value("moveEffects", Json::array())) {
        MoveEffect effect;
        effect.next = entry.value("next", -1);
        effect.tree = entry.value("tree", std::string{});
        effect.sound = entry.value("sound", std::string{});
        effect.offset = vec3(entry, "offset");
        effect.scale = entry.value("scale", 1.0f);
        effect.flags = entry.value("flags", 0U);
        effect.lifetime = entry.value("lifetime", 0.0f);
        effect.radius = entry.value("radius", 0.0f);
        effect.alphaMod = entry.value("alphaMod", s16{0});
        effect.color = entry.value("color", 0xFFFFFFFFU);
        stats.moveEffects.push_back(std::move(effect));
    }
    for (const Json& entry : root.value("moveStrikes", Json::array())) {
        MoveStrike strike;
        strike.type = entry.value("type", MoveStrike::kBursts);
        strike.hitRadius = entry.value("hitRadius", 0.0f);
        strike.radius = entry.value("radius", 0.0f);
        strike.delay = entry.value("delay", 0.0f);
        strike.maxTime = entry.value("maxTime", 0.0f);
        strike.arc = entry.value("arc", -1.0f);
        strike.offset = vec3(entry, "offset");
        strike.amount = entry.value("amount", 0.0f);
        // The original flies it half way between its least speed and its most.
        const f32 least = entry.value("speedMin", 0.0f);
        strike.speed = least + 0.5f * (entry.value("speedMax", least) - least);
        strike.angle = entry.value("angle", 0.0f);
        strike.damageType = entry.value("damageType", 0U);
        strike.hitEffect = entry.value("hitEffect", -1);
        strike.effect = entry.value("effect", -1);
        strike.loopEffect = entry.value("loopEffect", -1);
        strike.endFrame = entry.value("endFrame", -1);
        strike.flags = entry.value("flags", 0);
        strike.help = entry.value("help", -1);
        strike.next = entry.value("next", -1);
        strike.startFrame = entry.value("startFrame", 0);
        stats.moveStrikes.push_back(strike);
    }
    return stats;
}

} // namespace

Color MoveEffect::tint() const {
    return Color::rgba(static_cast<u8>((color >> 16) & 0xFF), static_cast<u8>((color >> 8) & 0xFF),
                       static_cast<u8>(color & 0xFF));
}

f32 MoveStrike::dimming() const {
    constexpr s32 kCombo = 0x2000;
    constexpr s32 kGreater = 0x20;
    constexpr s32 kLesser = 0x10;
    if ((flags & kCombo) != 0) {
        return -0.8f;
    }
    if ((flags & kGreater) != 0) {
        return -0.6f;
    }
    return (flags & kLesser) != 0 ? -0.4f : 0.0f;
}

std::vector<s32> ClassStats::strikesOf(s32 first) const {
    std::vector<s32> chain;
    // A chain is followed once round at most.
    for (s32 at = first; at >= 0 && static_cast<usize>(at) < moveStrikes.size() &&
                         chain.size() < moveStrikes.size();
         at = moveStrikes[static_cast<usize>(at)].next) {
        chain.push_back(at);
    }
    return chain;
}

s32 baseClassOf(s32 classIndex) {
    if (classIndex == kSumnerClass) {
        return kWizardClass;
    }
    if (classIndex < 0 || classIndex >= kClassCount) {
        return classIndex;
    }
    return classIndex % kStartingClassCount;
}

s32 archiveClassOf(s32 classIndex) {
    return classIndex == kSumnerClass ? kWizardClass : classIndex;
}

std::string_view classCode(s32 classIndex) {
    if (classIndex < 0 || classIndex >= kClassCount) {
        return {};
    }
    return kClassCodes[static_cast<usize>(classIndex)];
}

std::string_view colorCode(s32 color) {
    if (color < 0 || color >= kColorCount) {
        return {};
    }
    return kColorCodes[static_cast<usize>(color)];
}

std::optional<s32> classIndexOf(std::string_view code) {
    const std::string wanted = normalizeAssetName(code);
    for (s32 i = 0; i < kClassCount; ++i) {
        if (kClassCodes[static_cast<usize>(i)] == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<s32> colorIndexOf(std::string_view code) {
    const std::string wanted = normalizeAssetName(code);
    for (s32 i = 0; i < kColorCount; ++i) {
        if (kColorCodes[static_cast<usize>(i)] == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

Color playerColor(s32 color) {
    if (color < 0 || color >= kColorCount) {
        return Color::white();
    }
    return kPlayerColors[static_cast<usize>(color)];
}

Color boxTint(s32 color, bool active) {
    if (color < 0 || color >= kColorCount) {
        return Color::white();
    }
    return active ? kBoxTints[static_cast<usize>(color)] : kIdleBoxTints[static_cast<usize>(color)];
}

bool classUnlocked(s32 classIndex, u16 unlockMask) {
    if (classIndex < 0 || classIndex >= kClassCount) {
        return false;
    }
    if (classIndex < kStartingClassCount) {
        return true;
    }
    return (unlockMask & (1U << (classIndex - kStartingClassCount))) != 0;
}

u16 classUnlockMask(s32 classIndex) {
    if (classIndex < kStartingClassCount || classIndex >= kClassCount) {
        return 0;
    }
    return static_cast<u16>(1U << (classIndex - kStartingClassCount));
}

bool ClassDataSet::load(const std::filesystem::path& directory) {
    m_classes = {};
    m_loadedCount = 0;
    const AssetLocator assets(directory);
    for (s32 i = 0; i < kClassCount; ++i) {
        const std::string code(classCode(i));
        const auto native = assets.find(code + ".wad");
        const auto file = native ? native : assets.find(code + ".json");
        if (!file) {
            continue;
        }
        try {
            m_classes[static_cast<usize>(i)] = native ? parseNativeClassStats(readFile(*file))
                                                      : parseClassStats(readTextFile(*file));
            ++m_loadedCount;
        } catch (const std::exception& e) {
            log::warn("Class data: {}: {}", file->string(), e.what());
        }
    }
    if (m_loadedCount == 0) {
        log::warn("Class data: nothing readable under {}", paths::utf8(directory));
    }
    return m_loadedCount > 0;
}

const ClassStats* ClassDataSet::stats(s32 classIndex) const {
    if (classIndex < 0 || classIndex >= kClassCount) {
        return nullptr;
    }
    // A character plays on its own record (PlayerUpdateAtts loads the character's PDATA):
    // a beast's has fifty more on every base stat than its base class's. Sumner plays on the
    // wizard's, there being no seventeenth file, and a beast whose file is missing on its
    // base class's.
    const auto& own = m_classes[static_cast<usize>(classIndex)];
    if (own.has_value() && classIndex != kSumnerClass) {
        return &*own;
    }
    const s32 base = baseClassOf(classIndex);
    const auto& entry = m_classes[static_cast<usize>(base)];
    return entry.has_value() ? &*entry : nullptr;
}

} // namespace gdl::game
