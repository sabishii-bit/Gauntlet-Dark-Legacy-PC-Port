#include "expansions/dreamcast/audio/LegendsDreamcastAnnouncements.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <map>
#include <utility>

#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "expansions/dreamcast/hud/LegendsDreamcastHudLayout.h"
#include "game/characters/ClassData.h"

namespace gdl::game {

namespace {

constexpr u32 kAnnouncerBank = 1; ///< AUD_DATA.ROM's announce / ENGLISH
constexpr std::string_view kHasSound = "S_HAS";
constexpr std::string_view kPojoSound = "S_POJO2";

// Table 0x8c14f900 holds 125 records. Of the rest, 32 carry -1 and records 10, 26, 80 and 90
// carry 0, no voice; 57-79 and 102-109 name turbo attacks and combos from the class's own
// bank (5 to 12), which the character's voice says.
constexpr std::array<DreamcastHelpVoice, 65> kHelpVoices{{
    {0, "S_USEMAGIC"},       {1, "S_USEKEY"},         {2, "S_USEKEY2"},
    {3, "S_MAGICFULL"},      {4, "S_KEYFULL"},        {5, "S_TRAPSMAKE"},
    {6, "S_COLLECTPOT"},     {7, "S_USEMAGIC2"},      {8, "S_SAVEKEYS"},
    {14, "S_SHOOTINGMAGIC"}, {17, "S_COLLECTGOLD"},   {18, "S_DONTWASTE"},
    {20, "S_MULTIPLEHITS"},  {21, "S_AVOID"},         {22, "S_DESTROY"},
    {27, "S_SOMEBARRELS"},   {30, "S_XSTRENGTH"},     {31, "S_XARMORN"},
    {32, "S_XSPEED"},        {33, "S_XMAGIC"},        {34, "S_GAINEDLEVEL"},
    {35, "S_INVULVOX"},      {36, "S_INVISVOX"},      {37, "S_3WAYSHOTVOX"},
    {38, "S_REFLECTVOX"},    {39, "S_XRAYVOX"},       {40, "S_FIREAMVOX"},
    {41, "S_LGHTNGAMVOX"},   {42, "S_LIGHTAMVOX"},    {43, "S_ACIDAMVOX"},
    {47, "S_5WAYSHOTVOX"},   {48, "S_SUPERVOX"},      {49, "S_ANTIDEATHVOX"},
    {50, "S_NOWIT"},         {51, "S_STOPPEDVOX"},    {52, "S_REFLECTSHVOX"},
    {53, "S_LEVVOX"},        {54, "S_INVULVOX"},      {56, "S_TURBOATTACK"},
    {59, "S_TURBOATTACK"},   {62, "S_TURBOATTACK"},   {65, "S_TURBOATTACK"},
    {68, "S_TURBOATTACK"},   {71, "S_TURBOATTACK"},   {74, "S_TURBOATTACK"},
    {77, "S_TURBOATTACK"},   {81, "S_FIREBRVOX"},     {82, "S_ACIDBRVOX"},
    {83, "S_LGHTNGBRVOX"},   {84, "S_PHOENIXVOX"},    {85, "S_LIGHTBRVOX"},
    {86, "S_HAMMERVOX"},     {87, "S_RAPIDFIREVOX"},  {88, "S_GROWTHVOX"},
    {89, "S_SHRINKVOX"},     {91, "S_FIREWALLSHVOX"}, {92, "S_LGHTNGSHVOX"},
    {93, "S_POJOVOX"},       {94, "S_THROWMAGIC"},    {95, "S_SHIELDMAGIC"},
    {98, "S_MASKVOX"},       {99, "S_HORNSVOX"},      {100, "S_GAUNTLETVOX"},
    {101, "S_GAINEDLEVEL"},  {113, "S_TURBOBOOST"},
}};

/** The ids FUN_8c0e0fa0 never says plain (8c0e0fe0..8c0e106a): S_NOWIT and S_POJOVOX go to
 * FUN_8c0ddc20, S_SHRINKVOX and S_GAINEDLEVEL to FUN_8c0ddc40, whatever the party. */
constexpr std::array<u32, 4> kNameLed{0x10028, 0x10045, 0x10063, 0x1007c};

constexpr std::array<std::string_view, 2> kBannerVoices{"S_GRABGOLD", "S_SHOTSSTUN"};

/** Whether FUN_8c0e0fa0 hands `token` to FUN_8c0ddc40: 0x10045 and 0x1007c alone, and with
 * more than one player (0x8c287bb0 over 1) 0x1002a..0x10041 and 0x10044..0x1004a as well. */
bool composes(u32 token) {
    return (token >= 0x1002a && token <= 0x10041) || (token >= 0x10044 && token <= 0x1004a) ||
           token == 0x1007c;
}

} // namespace

struct LegendsDreamcastAnnouncements::Cache {
    struct Word {
        u32 token = 0;
        SoundClip clip;
    };
    std::map<std::string, Word, std::less<>> words;
    std::string bank;
};

std::span<const DreamcastHelpVoice> LegendsDreamcastAnnouncements::helpVoices() {
    return kHelpVoices;
}

std::optional<std::vector<std::string>> dreamcastSpeakerNames(s32 character, s32 color, bool pojo) {
    std::vector<std::string> names;
    if (pojo) {
        names.emplace_back(kPojoSound); // FUN_8c0dda60 names Pojo alone, without a colour
        return names;
    }
    const auto code = dreamcastClassCode(character);
    if (!code || color < 0 || color >= kColorCount) {
        return std::nullopt;
    }
    names.push_back(std::format("S_{}2", colorCode(color)));
    names.push_back(std::format("S_{}2", *code));
    return names;
}

bool LegendsDreamcastAnnouncements::load(const std::filesystem::path& nativeRoot) {
    m_cache.reset();
    LegendsDreamcastSounds disc;
    if (!disc.open(nativeRoot)) {
        return false;
    }
    auto cache = std::make_shared<Cache>();
    const auto keep = [&](std::string_view name) {
        if (cache->words.contains(name)) {
            return;
        }
        const auto token = disc.namedToken(name);
        if (!token || (*token >> 16U) != kAnnouncerBank) {
            return;
        }
        // A one-shot, whole; none for a loop or a bank file that is not there.
        const auto word = disc.phrase(std::array{*token});
        if (!word) {
            return;
        }
        cache->bank = word->bank;
        cache->words.emplace(std::string{name}, Cache::Word{*token, *word->steps.front().clip});
    };
    const auto keepNames = [&](const std::optional<std::vector<std::string>>& names) {
        if (names) {
            std::ranges::for_each(*names, keep);
        }
    };
    for (const DreamcastHelpVoice& voice : kHelpVoices) {
        keep(voice.name);
    }
    keep(kHasSound);
    std::ranges::for_each(kBannerVoices, keep);
    for (s32 character = 0; character < kClassCount; ++character) {
        for (s32 color = 0; color < kColorCount; ++color) {
            keepNames(dreamcastSpeakerNames(character, color, false));
        }
    }
    keepNames(dreamcastSpeakerNames(-1, -1, true));
    if (cache->words.empty()) {
        return false;
    }
    m_cache = std::move(cache);
    return true;
}

std::optional<SoundSequence>
LegendsDreamcastAnnouncements::resolve(std::span<const std::string_view> lines,
                                       std::optional<AnnouncementSubject> subject) const {
    if (!m_cache) {
        return std::nullopt;
    }
    const auto word = [&](std::string_view name) -> const Cache::Word* {
        const auto found = m_cache->words.find(name);
        return found == m_cache->words.end() ? nullptr : &found->second;
    };
    const auto helpLine = [&](std::string_view name) -> const Cache::Word* {
        return std::ranges::contains(kHelpVoices, name, &DreamcastHelpVoice::name) ? word(name)
                                                                                   : nullptr;
    };
    std::vector<const Cache::Word*> words;
    if (lines.size() == 1) {
        const auto* const line = helpLine(lines.front());
        if (line == nullptr || std::ranges::contains(kNameLed, line->token)) {
            return std::nullopt;
        }
        words.push_back(line);
    } else if (lines.size() == 2 && lines.front() == kHasSound) {
        const auto* const line = helpLine(lines.back());
        if (line == nullptr || !composes(line->token) || !subject) {
            return std::nullopt;
        }
        const auto names = dreamcastSpeakerNames(subject->character, subject->color, subject->pojo);
        if (!names) {
            return std::nullopt;
        }
        for (const std::string& name : *names) {
            words.push_back(word(name));
        }
        words.push_back(word(kHasSound));
        words.push_back(line);
        if (std::ranges::contains(words, nullptr)) {
            return std::nullopt;
        }
    } else {
        return std::nullopt;
    }
    SoundSequence result;
    for (const Cache::Word* said : words) {
        result.steps.push_back({&said->clip});
    }
    result.volume = kVolume;
    result.bank = m_cache->bank;
    // The line's index, then each name's a byte above it: one call per distinct phrase.
    result.call = words.back()->token & 0xffffU;
    u32 shift = 16;
    for (usize i = 0; i + 2 < words.size(); ++i, shift += 8) {
        const u32 index = words[i]->token & 0xffffU;
        if (index > 0xffU || shift > 24) {
            return std::nullopt;
        }
        result.call |= index << shift;
    }
    return result;
}

std::optional<u32> LegendsDreamcastAnnouncements::bannerVoice(std::string_view name) const {
    if (!m_cache || !std::ranges::contains(kBannerVoices, name)) {
        return std::nullopt;
    }
    const auto found = m_cache->words.find(name);
    return found == m_cache->words.end() ? std::nullopt : std::optional{found->second.token};
}

} // namespace gdl::game
