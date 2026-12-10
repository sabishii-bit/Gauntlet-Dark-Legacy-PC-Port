#include "expansions/dreamcast/shop/LegendsDreamcastShopSounds.h"

#include <cctype>
#include <format>
#include <vector>

#include "expansions/dreamcast/hud/LegendsDreamcastHudLayout.h"
#include "game/audio/ShopMusic.h"
#include "game/characters/ClassData.h"
#include "game/players/PickupVoices.h"

namespace gdl::game {

namespace {

/** A Dreamcast stage's folder: "level", its world's letter and its number. */
constexpr std::string_view kStagePrefix = "level";
constexpr char kSecretWorld = 'S';
constexpr char kTowerWorld = 'T';
constexpr std::string_view kHasSound = "S_HAS";
constexpr std::string_view kGainedLevelSound = "S_GAINEDLEVEL";
constexpr std::string_view kPojoSound = "S_POJO2";

} // namespace

std::optional<char> LegendsDreamcastShopSounds::musicRealm(std::string_view levelName) {
    if (levelName.size() > kStagePrefix.size() && levelName.starts_with(kStagePrefix)) {
        const auto world = static_cast<char>(
            std::toupper(static_cast<unsigned char>(levelName[kStagePrefix.size()])));
        if (world == kSecretWorld) {
            return std::nullopt; // the secret world has no SHOP bank
        }
        if (world == kTowerWorld || (world >= 'A' && world <= 'H')) {
            return shopMusicRealm(std::string_view{&world, 1});
        }
    }
    return shopMusicRealm(levelName);
}

std::optional<std::string_view> LegendsDreamcastShopSounds::cueSound(ShopCue cue) {
    switch (cue) {
    case ShopCue::CursorNext: return "S_SECRETCLOCK2"; // table 8c14c290: down
    case ShopCue::CursorPrevious: return "S_SECRETCLOCK1";
    case ShopCue::Bought:
    case ShopCue::Sold: return "S_PICKUPMAGIC"; // FUN_8c0e0cc0's sound 0x22
    case ShopCue::Refused: return "S_NO";       // FUN_8c0e08c0's 0x12
    case ShopCue::Select:
    case ShopCue::LevelGained:
    case ShopCue::InventoryShown: return std::nullopt;
    }
    return std::nullopt;
}

bool LegendsDreamcastShopSounds::cuePanned(ShopCue cue) {
    return cue != ShopCue::Refused;
}

f32 LegendsDreamcastShopSounds::seatPan(s32 seat) {
    const s32 pan = seat >= 0 && seat < static_cast<s32>(kSeatPans.size())
                        ? kSeatPans.at(static_cast<usize>(seat))
                        : kCentrePan;
    return static_cast<f32>(pan - kCentrePan) / 128.0f;
}

std::optional<std::vector<std::string>>
LegendsDreamcastShopSounds::levelPhrase(const CharacterSave& save) {
    std::vector<std::string> names;
    if (PickupVoices::carriesPojo(save)) {
        names.emplace_back(kPojoSound); // FUN_8c0dda60 names Pojo alone, without a colour
    } else {
        const auto code = dreamcastClassCode(save.character);
        if (!code || save.color < 0 || save.color >= kColorCount) {
            return std::nullopt;
        }
        names.push_back(std::format("S_{}2", colorCode(save.color)));
        names.push_back(std::format("S_{}2", *code));
    }
    names.emplace_back(kHasSound);
    names.emplace_back(kGainedLevelSound);
    return names;
}

bool LegendsDreamcastShopSounds::open(const std::filesystem::path& nativeRoot,
                                      const ShopSoundsSetup& setup) {
    m_realm = musicRealm(setup.levelName);
    return m_sounds.open(nativeRoot);
}

std::optional<SoundHandle> LegendsDreamcastShopSounds::play(SoundPlayer& output,
                                                            const std::string& name, f32 volume,
                                                            bool loop, SoundCategory category) {
    const auto token = m_sounds.namedToken(name);
    if (!token) {
        return std::nullopt;
    }
    const SoundHandle handle = m_sounds.play(output, *token, volume, loop, category);
    if (handle == kNoSound) {
        return std::nullopt;
    }
    std::erase_if(m_started, [&](SoundHandle started) { return !output.isPlaying(started); });
    m_started.push_back(handle);
    return handle;
}

std::optional<SoundHandle> LegendsDreamcastShopSounds::startMusic(SoundPlayer& output) {
    if (!m_realm) {
        return kNoSound;
    }
    return play(output, std::format("S_SHOP_{}", *m_realm), kMusicVolume, true,
                SoundCategory::Music);
}

std::optional<SoundHandle> LegendsDreamcastShopSounds::playCue(SoundPlayer& output,
                                                               const ShopEvent& event) {
    const auto name = cueSound(event.cue);
    if (!name) {
        return std::nullopt;
    }
    const auto handle =
        play(output, std::string{*name}, kEffectVolume, false, SoundCategory::Effects);
    if (handle && cuePanned(event.cue)) {
        output.setPan(*handle, seatPan(event.player));
    }
    return handle;
}

std::optional<SoundHandle> LegendsDreamcastShopSounds::levelGained(SoundPlayer& output,
                                                                   const PartyMember& member,
                                                                   SoundHandle after) {
    const auto names = levelPhrase(member.save);
    if (!names) {
        return std::nullopt;
    }
    std::vector<u32> tokens;
    for (const std::string& name : *names) {
        const auto token = m_sounds.namedToken(name);
        if (!token) {
            return std::nullopt;
        }
        tokens.push_back(*token);
    }
    const auto phrase = m_sounds.phrase(tokens);
    if (!phrase) {
        return std::nullopt;
    }
    const SoundHandle handle =
        output.playAfter(after, *phrase, kAnnouncerVolume, SoundCategory::Effects);
    if (handle == kNoSound) {
        return std::nullopt;
    }
    output.setPan(handle, seatPan(member.player));
    m_started.push_back(handle);
    return handle;
}

std::optional<SoundHandle> LegendsDreamcastShopSounds::startTallyLoop(SoundPlayer& output) {
    return play(output, std::format("S_TALLYSFX{}", m_realm.value_or(kTallyFallbackRealm)),
                kTallyVolume, true, SoundCategory::Effects);
}

void LegendsDreamcastShopSounds::stop(SoundPlayer& output) {
    // The clips are this object's: nothing it started may outlive it.
    for (const SoundHandle handle : m_started) {
        output.stop(handle);
    }
    m_started.clear();
}

} // namespace gdl::game
