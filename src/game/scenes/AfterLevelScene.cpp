#include "game/scenes/AfterLevelScene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/audio/ShopMusic.h"
#include "game/config/ControlProfiles.h"
#include "game/players/PickupVoices.h"
#include "game/shop/ShopLayout.h"
#include "game/shop/ShopOrders.h"
#include "game/widgets/MenuFont.h"
#include "game/widgets/OptionMenu.h"
#include "game/widgets/PointerTargets.h"
#include "game/widgets/SceneInput.h"

namespace gdl::game {
namespace {
constexpr std::string_view kHelpTextPrefix = "help";
constexpr std::string_view kSelectSound = "S_OPTMENUSEL";
constexpr std::string_view kCursorNextSound = "S_SECRETCLOCK2";
constexpr std::string_view kCursorPreviousSound = "S_SECRETCLOCK1";
constexpr std::string_view kTradeSound = "S_PICKUPMAGIC";
constexpr std::string_view kRefusedSound = "S_NO";
constexpr std::string_view kInventorySound = "S_STNDGLASS";
constexpr std::string_view kHasSound = "S_HAS";
constexpr std::string_view kGainedLevelSound = "S_GAINEDLEVEL";
constexpr std::string_view kPojoName = "S_POJO2";
constexpr std::string_view kSoundDirectory = "audio";
constexpr s32 kInitialScrollSpeed = 2; ///< pixels per 60 Hz tick

/** Dark Legacy's sound for `cue` from COMMON; none for the level gained, which is a line. */
std::string_view cueSound(ShopCue cue) {
    switch (cue) {
    case ShopCue::Select: return kSelectSound;
    case ShopCue::CursorNext: return kCursorNextSound;
    case ShopCue::CursorPrevious: return kCursorPreviousSound;
    case ShopCue::Bought:
    case ShopCue::Sold: return kTradeSound;
    case ShopCue::Refused: return kRefusedSound;
    case ShopCue::InventoryShown: return kInventorySound;
    case ShopCue::LevelGained: break;
    }
    return {};
}

MenuInput shopInput(MenuInput input, const GameConfig& config, s32 player) {
    if (input.devices == nullptr) {
        return input;
    }
    const SceneInput devices{*input.devices, config};
    const auto& bindings = menuBindings(config, player);
    // Retail has separate Buy, Sell and Exit buttons. Keep Start as an alias, but
    // shared Select/Start presses (Enter) remain purchases even when scrolling drops them.
    const bool start = input.start && !input.select;
    input.back = devices.pressed(player, bindings.shopSell, bindings.padShopSell);
    input.start = start || devices.pressed(player, bindings.shopExit, bindings.padShopExit);
    return input;
}

/** Whether input slot `slot` pressed its own walking right (`right`) or left this poll, leaving
 * out every key and button its menus or shop give another meaning, the menus' opposite way
 * among them: such a press keeps that meaning alone. */
bool walkedSideways(const SceneInput& devices, s32 slot, const MenuBindings& menu, bool right,
                    const PlayBindings& walk) {
    const std::vector<Key>& opposite = right ? menu.left : menu.right;
    const std::vector<PadButton>& padOpposite = right ? menu.padLeft : menu.padRight;
    const std::array keyMeanings{&menu.up,       &menu.down,   &opposite,    &menu.select,
                                 &menu.back,     &menu.start,  &menu.escape, &menu.shopSell,
                                 &menu.shopExit, &menu.console};
    const std::array buttonMeanings{&menu.padUp,       &menu.padDown,    &padOpposite,
                                    &menu.padSelect,   &menu.padBack,    &menu.padStart,
                                    &menu.padShopSell, &menu.padShopExit};
    const auto own = [](auto bound, const auto& meanings) {
        std::erase_if(bound, [&](const auto value) {
            return std::ranges::any_of(
                meanings, [&](const auto* list) { return std::ranges::contains(*list, value); });
        });
        return bound;
    };
    return devices.pressed(slot, own(right ? walk.right : walk.left, keyMeanings),
                           own(right ? walk.padRight : walk.padLeft, buttonMeanings));
}
} // namespace
template <class Ask> std::optional<SoundHandle> AfterLevelScene::askLookSounds(Ask ask) {
    if (m_lookSounds == nullptr || m_services->sounds == nullptr) {
        return std::nullopt;
    }
    try {
        return ask(*m_lookSounds);
    } catch (const std::exception& error) {
        log::warn("Results and shop look sounds: {}", error.what());
        return std::nullopt;
    }
}
MenuInput AfterLevelScene::captureLocalInput(s32 seat, MenuInput input, s32 inputSlot) const {
    const auto lane = std::ranges::find(m_session.lanes(), seat,
                                        [](const ShopLane& value) { return value.member.player; });
    if (!m_open || lane == m_session.lanes().end() || lane->phase != ShopPhase::Shopping) {
        return input;
    }
    if (m_services->config != nullptr) {
        input = shopInput(std::move(input), *m_services->config, inputSlot);
    }
    if (m_look == nullptr) {
        return input; // Dark Legacy's list is seen scrolling: its trades wait for it
    }
    // Another look shows a list of its own, not Dark Legacy's: a trade waits for that list
    // alone, dropped while its rows still move and taken at once on the row it shows at rest.
    input.rowShown = true;
    if (m_look->tradesSideways()) {
        // Right buys and left sells one of the row shown, once a press, right before left
        // where both are pressed: the menus' right and left and the player's own walking
        // right and left. Neither moves the cursor, held or not.
        bool buy = input.right;
        bool sell = input.left;
        if (m_services->config != nullptr && input.devices != nullptr) {
            const GameConfig& config = *m_services->config;
            const SceneInput devices{*input.devices, config};
            const MenuBindings& menu = menuBindings(config, inputSlot);
            const PlayBindings& walk = playBindings(config, inputSlot);
            buy = buy || walkedSideways(devices, inputSlot, menu, true, walk);
            sell = sell || walkedSideways(devices, inputSlot, menu, false, walk);
        }
        input.left = input.right = input.leftHeld = input.rightHeld = false;
        if ((buy || sell) && !input.select && !input.back) {
            input.select = buy;
            input.back = !buy;
            input.tradeInPlace = true;
        }
    }
    if (m_look->rowsMoving(seat)) {
        input.select = input.back = input.tradeInPlace = false;
    }
    return input;
}
bool AfterLevelScene::open(RenderDevice& device, const GameServices& services,
                           std::span<const PartyMember> party,
                           std::span<const LevelResults> results, const std::array<s32, 3>& maxima,
                           std::string_view levelName, ShopVisit visit, bool bossLevel,
                           std::string_view worldGame) {
    close();
    m_bossLevel = bossLevel;
    m_services = &services;
    m_device = &device;
    m_time = 0;
    m_frameTime = 0;
    m_elapsed = 0;
    try {
        ShopCatalog catalog;
        ClassDataSet classes;
        const bool expanded = services.strings != nullptr && services.config != nullptr &&
                              services.config->game.expandedShop;
        if (!loadShopCatalog(catalog, services.unpackedRoot, expanded, services.strings) ||
            !loadBanks(services, classes)) {
            close();
            return false;
        }
        // do_shop branches to state 20 for saved realm 8, level index 3 (H4).
        if (visit == ShopVisit::Level && levelName == "H4") {
            visit = ShopVisit::Completion;
        }
        m_session.start(party, results, maxima, classes, std::move(catalog), visit);
        predecode(m_session.catalog(), party);
        resetScroll();
        openLook({.visit = m_session.visit(),
                  .levelName = levelName,
                  .bossLevel = bossLevel,
                  .party = party,
                  .worldGame = worldGame});
        m_open = true;
    } catch (const std::exception& e) {
        log::warn("After-level screen: {}", e.what());
        close();
        return false;
    }
    // Confirmation and spoken-phrase durations participate in shop completion,
    // including on peers without an audio device. Music and tally loops do not.
    try {
        loadCommon();
        loadVoices(party);
    } catch (const std::exception& e) {
        log::warn("Shop sound sources: {}", e.what());
    }
    if (m_services->sounds != nullptr) {
        loadMusicBank(levelName);
        startMusic();
    }
    // The panel alone opens straight onto its cue; the rest follow the player's presses.
    for (const auto& event : m_session.takeEvents()) {
        playCue(event);
    }
    log::info("After-level tally/shop: {} players, {} catalog items", party.size(),
              m_session.catalog().items().size());
    return true;
}
bool AfterLevelScene::loadBanks(const GameServices& services, ClassDataSet& classes) {
    if (!classes.load(services.unpackedRoot / "pdata") ||
        !m_select.load(services.unpackedRoot / "SELECT") ||
        !m_inventory.load(services.unpackedRoot / "INVENTORY") ||
        !m_static.load(services.unpackedRoot / "STATIC") ||
        !loadMenuFont(m_font, services.unpackedRoot, 16) ||
        !m_titles.load(services.unpackedRoot / "text/english.json")) {
        return false;
    }
    if (services.strings != nullptr) {
        m_titles.translate(*services.strings, kHelpTextPrefix);
    }
    const auto* font = texture("FONT32");
    m_glow = texture("FONT32_GLOW");
    if (font == nullptr || m_glow == nullptr ||
        !m_boxes.load(*m_device, services.unpackedRoot, services.strings)) {
        return false;
    }
    m_text.setFont(&m_font, font);
    return true;
}
void AfterLevelScene::predecode(const ShopCatalog& catalog, std::span<const PartyMember> members) {
    for (const auto& item : catalog.items()) {
        if (!item.texture.empty() && texture(item.texture) == nullptr) {
            throw FormatError("shop: missing icon " + item.texture);
        }
    }
    for (const auto* name : {"SHOP_SCROLL_1", "SHOP_SCROLL_2", "SHP_GOLD", "SHP_BONES", "SHP_EXP",
                             "S1_BORDER", "S2_BORDER", "MORE_UP", "MORE_DOWN", "WINDOW_EMPTY"}) {
        if (texture(name) == nullptr) {
            throw FormatError(std::format("shop: missing artwork {}", name));
        }
    }
    for (s32 player = 0; player < 4; ++player) {
        texture(std::format("S1_PLYR{}", player + 1));
        texture(std::format("S2_PLYR{}", player + 1));
    }
    for (const auto& member : members) {
        texture(std::format("SHOP_TOP_{}", colorCode(member.save.color)));
    }
}
void AfterLevelScene::resetScroll() {
    m_scroll.fill(ShopLayout::make(m_session.catalog().items(), 0, m_font.height()).target);
    m_scrollSpeed.fill(kInitialScrollSpeed);
}
void AfterLevelScene::loadCommon() {
    m_common.load(m_services->unpackedRoot / kSoundDirectory / "COMMON");
}
void AfterLevelScene::loadMusicBank(std::string_view levelName) {
    m_tallyCue.reset();
    m_musicCue.reset();
    try {
        // Dark Legacy's bank stays loaded under the look's music: the tally may loop it.
        const std::string bank = std::format("SHOP_{}", shopMusicRealm(levelName));
        if (m_musicBank.load(m_services->unpackedRoot / kSoundDirectory / bank)) {
            m_tallyCue = m_musicBank.find(std::format("S_TALLYSFX{}", bank.back()));
            m_musicCue = m_musicBank.find("S_" + bank);
        }
    } catch (const std::exception& e) {
        log::warn("Shop audio: {}", e.what());
    }
}
void AfterLevelScene::startMusic() {
    if (m_services->sounds == nullptr) {
        return;
    }
    if (const auto ownMusic =
            askLookSounds([&](ShopSounds& look) { return look.startMusic(*m_services->sounds); })) {
        m_music = *ownMusic;
        return;
    }
    if (!m_musicCue.has_value()) {
        return;
    }
    try {
        m_music =
            m_services->sounds->play(m_musicBank.sequence(*m_musicCue), 1, SoundCategory::Music);
    } catch (const std::exception& e) {
        log::warn("Shop audio: {}", e.what());
    }
}
void AfterLevelScene::loadVoices(std::span<const PartyMember> party) {
    m_narrator.load(m_services->unpackedRoot / kSoundDirectory / "VOICE1");
    m_narratorSecond.load(m_services->unpackedRoot / kSoundDirectory / "VOICE2");
    for (const auto& member : party) {
        // The unlockable classes speak with the voice of the class they shadow.
        const s32 named = member.save.character < kSumnerClass
                              ? member.save.character
                              : member.save.character % kStartingClassCount;
        auto& bank = m_voices[static_cast<usize>(std::clamp(member.player, 0, 3))];
        bank = SoundSet{};
        bank.load(m_services->unpackedRoot / kSoundDirectory / classCode(named));
    }
}
void AfterLevelScene::openLook(const ShopSoundsSetup& setup) {
    ShopStyles* const styles = m_services->shopStyles;
    if (styles == nullptr || m_services->config == nullptr) {
        return;
    }
    // The campaign's last results and Final Stats are Dark Legacy's own pages: no other game
    // has them to show.
    if (setup.visit == ShopVisit::Completion || setup.visit == ShopVisit::FinalStats) {
        return;
    }
    const std::string& chosen = m_services->config->display.shopStyle;
    if (chosen == kDarkLegacyShopStyle) {
        return;
    }
    // A look no installed expansion offers, or offers unusable, is kept in the settings and
    // drawn as Dark Legacy's. The catalog looks on disk afresh at each ask: ask it once.
    const auto offers = styles->offers();
    const auto offered = std::ranges::find(offers, chosen, &ShopStyleOffer::id);
    if (offered == offers.end() || !offered->usable) {
        return;
    }
    m_look = styles->open(chosen, *m_device, m_lender, setup.party);
    if (m_look == nullptr || m_services->sounds == nullptr) {
        return;
    }
    try {
        m_lookSounds = styles->openSounds(chosen, setup);
    } catch (const std::exception& error) {
        log::warn("Results and shop look {}: its sounds did not open, Dark Legacy's are heard: {}",
                  chosen, error.what());
    }
}
void AfterLevelScene::keepLookSound(std::optional<SoundHandle> handle) {
    if (handle.has_value() && *handle != kNoSound) {
        m_outputEffects.push_back(*handle);
    }
}
void AfterLevelScene::releaseLook() {
    if ((m_look != nullptr || m_retiredLook != nullptr) && m_device != nullptr) {
        // Its last frame may still be drawing: direct backends keep no lease on its pictures.
        m_device->waitIdle();
    }
    m_look.reset();
    m_retiredLook.reset();
    m_lookEvents.clear();
}
void AfterLevelScene::stopScreenSounds() {
    if (m_services->sounds != nullptr) {
        for (const auto handle : m_outputEffects) {
            m_services->sounds->stop(handle);
        }
    }
    m_outputEffects.clear();
    if (m_services->sounds != nullptr && m_tallySound != kNoSound) {
        m_services->sounds->stop(m_tallySound);
    }
    m_tallySound = kNoSound;
    if (m_services->sounds != nullptr && m_music != kNoSound) {
        m_services->sounds->stop(m_music);
    }
    m_music = kNoSound;
}
void AfterLevelScene::releaseLookSounds() {
    if (m_lookSounds == nullptr) {
        return;
    }
    // Every handle it gave is stopped already; the rest are its own.
    try {
        if (m_services->sounds != nullptr) {
            m_lookSounds->stop(*m_services->sounds);
        }
    } catch (const std::exception& error) {
        log::warn("Results and shop look sounds: {}", error.what());
    }
    m_lookSounds.reset();
}
void AfterLevelScene::close() {
    releaseLook();
    stopScreenSounds();
    m_tallyCue.reset();
    m_musicCue.reset();
    m_tallySilent = false;
    releaseLookSounds();
    m_effects.clear();
    m_announcement = Effect{};
    m_lastSounds.clear();
    m_pointerTargets.clear();
    m_hoverTargets.fill(std::nullopt);
    m_lastPointer.fill(std::nullopt);
    m_pointerTransform = Mat4{1};
    m_glow = nullptr;
    m_text.setFont(nullptr, nullptr);
    m_boxes.release();
    m_select.releaseTextures();
    m_inventory.releaseTextures();
    m_static.releaseTextures();
    m_device = nullptr;
    m_open = false;
    m_live = false;
    m_visiting = false;
    m_inputSlots = kOwnInputSlots;
    m_tradesHeld.fill(false);
    m_liveCatalog = {};
    m_liveLevelName.clear();
    m_liveMembers.clear();
    m_lookTried.clear();
    m_liveTrades.clear();
}
std::string_view AfterLevelScene::text(std::string_view id) const {
    return m_services->strings != nullptr ? m_services->strings->get(id) : std::string_view{};
}
const Texture* AfterLevelScene::texture(std::string_view name) {
    for (auto* bank : {&m_select, &m_inventory, &m_static}) {
        if (const auto index = bank->find(name)) {
            return &bank->texture(*m_device, *index);
        }
    }
    return nullptr;
}
AfterLevelScene::Effect AfterLevelScene::effect(SoundSet& bank, std::string_view name, bool heard) {
    return effect(bank, name, Effect{}, heard);
}
AfterLevelScene::Effect AfterLevelScene::effect(SoundSet& bank, std::string_view name,
                                                const Effect& after, bool heard) {
    m_lastSounds.emplace_back(name);
    const auto index = bank.find(name);
    if (!index.has_value()) {
        return after;
    }
    SoundSequence sequence;
    try {
        sequence = bank.sequence(*index);
    } catch (const std::exception& e) {
        log::warn("Shop sound source {}: {}", name, e.what());
        return after;
    }
    Effect result = after;
    result.timing.append(SpeechTiming::of(sequence));
    if (result.timing.playing()) {
        m_effects.push_back(result.timing);
    }
    if (heard && m_services->sounds != nullptr) {
        try {
            result.handle = m_services->sounds->playAfter(after.handle, sequence);
            if (result.handle != kNoSound) {
                m_outputEffects.push_back(result.handle);
            }
        } catch (const std::exception& e) {
            log::warn("Shop sound playback {}: {}", name, e.what());
        }
    }
    return result;
}
void AfterLevelScene::advanceEffects(f64 seconds) {
    for (auto& effect : m_effects) {
        effect.advance(seconds);
    }
    m_announcement.timing.advance(seconds);
    std::erase_if(m_effects, [](const SpeechTiming& effect) { return !effect.playing(); });
    if (m_services->sounds != nullptr) {
        std::erase_if(m_outputEffects, [this](SoundHandle handle) {
            return !m_services->sounds->isPlaying(handle);
        });
    }
}
void AfterLevelScene::announceLevel(s32 player) {
    // AudioWithName: the character's name from its own bank (Pojo's while it carries him),
    // then "has" and "gained a level" from the narrator's.
    const auto lane = std::ranges::find(m_session.lanes(), player,
                                        [](const ShopLane& lane) { return lane.member.player; });
    if (lane == m_session.lanes().end()) {
        return;
    }
    const CharacterSave& save = lane->member.save;
    // Sumner speaks of one player at a time: a second announcement waits for the first to
    // end, in the order the players reached their level panels. The look's own game may say
    // the whole line instead, Dark Legacy's still timing it.
    const auto own = askLookSounds([&](ShopSounds& look) {
        return look.levelGained(*m_services->sounds, lane->member, m_announcement.handle);
    });
    const bool heard = !own.has_value();
    Effect after = m_announcement;
    if (PickupVoices::carriesPojo(save)) {
        after = effect(m_narratorSecond.find(kPojoName) ? m_narratorSecond : m_narrator, kPojoName,
                       after, heard);
    } else {
        after = effect(m_voices[static_cast<usize>(std::clamp(player, 0, 3))],
                       PickupVoices::nameOf(save.character, save.color), after, heard);
    }
    for (const std::string_view name : {kHasSound, kGainedLevelSound}) {
        after =
            effect(m_narratorSecond.find(name) ? m_narratorSecond : m_narrator, name, after, heard);
    }
    if (own.has_value() && *own != kNoSound) {
        after.handle = *own; // a silent line leaves the next waiting on the one before it
    }
    keepLookSound(own);
    m_announcement = after;
}
void AfterLevelScene::playCue(const ShopEvent& event) {
    if (event.cue == ShopCue::LevelGained) {
        announceLevel(event.player);
        return;
    }
    std::optional<SoundHandle> own;
    if (m_cuesHeard) {
        own = askLookSounds(
            [&](ShopSounds& look) { return look.playCue(*m_services->sounds, event); });
    }
    effect(m_common, cueSound(event.cue), m_cuesHeard && !own.has_value());
    keepLookSound(own);
}
bool AfterLevelScene::update(f64 seconds, const ShopSession::Inputs& inputs,
                             const std::array<s32, 4>* potions, ShopSession::Inputs* accepted,
                             bool committed) {
    if (!m_open || (m_live && !m_visiting) || !std::isfinite(seconds) || seconds < 0) {
        return false;
    }
    if (m_retiredLook != nullptr) {
        m_device->waitIdle(); // the frame it threw in is drawn
        m_retiredLook.reset();
    }
    advanceEffects(seconds);
    m_lastSounds.clear();
    m_elapsed += seconds;
    m_time = std::fmod(m_time + seconds, 85.0 / 60.0);
    m_frameTime = std::fmod(m_frameTime + seconds, 2.5);
    std::array<bool, 4> wasScrolling{};
    std::array<bool, 4> waiting{};
    auto heard = inputs;
    for (const auto& lane : m_session.lanes()) {
        const auto player = static_cast<usize>(lane.member.player);
        // Only what this peer's devices read is taken as its own: a step from the room was
        // taken by the peer that pressed it, through that peer's look.
        const bool own = !committed && heard[player].devices != nullptr;
        if (own) {
            heard[player] = captureLocalInput(lane.member.player, std::move(heard[player]),
                                              m_inputSlots.at(player));
        }
        wasScrolling[player] = listScrolling(lane);
        // A press of this peer's waits for the list it shows; one from the room for Dark
        // Legacy's, unless the look it was pressed under showed the row.
        waiting[player] =
            (own ? tradeWaits(lane) : wasScrolling[player] && !heard[player].rowShown) ||
            m_tradesHeld.at(player);
        // do_shopping reads buy/sell edges only when the prior scroll speed is zero.
        // Discard the edge rather than queueing a transaction for a different row.
        if (!committed && lane.phase == ShopPhase::Shopping && waiting[player]) {
            heard[player].select = false;
            heard[player].back = false;
        }
    }
    if (!committed) {
        pointerInput(heard, waiting);
    }
    if (accepted != nullptr) {
        *accepted = heard;
    }
    m_session.update(seconds, heard, potions);
    if (m_visiting) {
        noteLiveTrades();
    }
    updateTallySound();
    for (const auto& lane : m_session.lanes()) {
        const auto player = static_cast<usize>(lane.member.player);
        const auto layout =
            ShopLayout::make(m_session.catalog().items(), lane.cursor, m_font.height());
        if (lane.scrollJump) {
            m_scroll[player] = layout.target;
            m_scrollSpeed[player] = kInitialScrollSpeed;
        } else {
            if (wasScrolling[player]) {
                m_scrollSpeed[player] += lane.navigationSteps;
            } else {
                m_scrollSpeed[player] = kInitialScrollSpeed;
            }
            const f32 step = static_cast<f32>(std::min(seconds, 60.0)) * 60 *
                             static_cast<f32>(m_scrollSpeed[player]);
            m_scroll[player] += std::clamp(layout.target - m_scroll[player], -step, step);
            if (m_scroll[player] == layout.target) {
                m_scrollSpeed[player] = kInitialScrollSpeed;
            }
        }
    }
    for (const auto& event : m_session.takeEvents()) {
        playCue(event);
        if (m_look != nullptr) {
            m_lookEvents.push_back(event);
        }
    }
    if (m_lookSounds != nullptr && m_services->sounds != nullptr) {
        try {
            m_lookSounds->update(*m_services->sounds, m_session, m_cuesHeard);
        } catch (const std::exception& error) {
            log::warn("Results and shop look sounds: {}", error.what());
        }
    }
    // Retain do_shop's final-effect wait, but measure native clip durations in
    // simulation time. A slow, absent or failed output device cannot hold travel.
    return m_session.finished() && m_effects.empty();
}

std::optional<usize> AfterLevelScene::captureOnlinePointer(s32 seat, MenuInput& input) {
    if (!m_open || seat < 0 || seat >= 4) {
        return std::nullopt;
    }
    std::array<bool, 4> waiting{};
    for (const auto& lane : m_session.lanes()) {
        waiting[static_cast<usize>(lane.member.player)] = tradeWaits(lane);
    }
    ShopSession::Inputs inputs{};
    inputs[static_cast<usize>(seat)] = input;
    std::array<s32, 4> focus{-1, -1, -1, -1};
    pointerInput(inputs, waiting, &focus, seat);
    input = std::move(inputs[static_cast<usize>(seat)]);
    const auto row = focus[static_cast<usize>(seat)];
    return row < 0 ? std::nullopt : std::optional{static_cast<usize>(row)};
}

bool AfterLevelScene::abandonLane(s32 seat) {
    if (!m_open) {
        return false;
    }
    m_session.abandon(seat);
    return true;
}
bool AfterLevelScene::focusOnline(s32 seat, usize row) {
    return m_open && m_session.focus(seat, row);
}

bool AfterLevelScene::listScrolling(const ShopLane& lane) const {
    const auto layout = ShopLayout::make(m_session.catalog().items(), lane.cursor, m_font.height());
    return m_scroll[static_cast<usize>(lane.member.player)] != layout.target;
}
bool AfterLevelScene::tradeWaits(const ShopLane& lane) const {
    return m_look != nullptr ? m_look->rowsMoving(lane.member.player) : listScrolling(lane);
}
Rect AfterLevelScene::laneArea(const ShopLane& lane) const {
    if (m_look != nullptr) {
        return m_look->laneArea(lane.member.player);
    }
    return {static_cast<f32>(lane.member.player * StatusBoxPainter::kWidth), 0,
            StatusBoxPainter::kWidth, StatusBoxPainter::kY};
}
void AfterLevelScene::pointerInput(ShopSession::Inputs& inputs, const std::array<bool, 4>& waiting,
                                   std::array<s32, 4>* focus, s32 onlyPlayer) {
    for (const auto& lane : m_session.lanes()) {
        if (onlyPlayer >= 0 && lane.member.player != onlyPlayer) {
            continue;
        }
        const auto player = static_cast<usize>(lane.member.player);
        const bool rightClick = inputs[player].pointerBack;
        inputs[player].pointerBack = false; // Sell needs a row, not just the lane's background.
        auto& input = inputs[player];
        input = mapMenuPointer(std::move(input), m_pointerTransform, laneArea(lane));
        // A pointer chooses where it appears and once it has moved a little, never while
        // it only rests where the rows scroll under it.
        const bool moved = input.pointer && pointerMoved(m_lastPointer[player], *input.pointer,
                                                         OptionMenu::kHoverMotion);
        if (moved) {
            m_lastPointer[player] = input.pointer;
        } else if (!input.pointer) {
            m_lastPointer[player].reset();
        }
        const bool keyboard = input.up || input.down || input.left || input.right || input.select ||
                              input.back || input.start || input.upHeld || input.downHeld ||
                              input.leftHeld || input.rightHeld;
        if (!input.pointer || keyboard || lane.phase == ShopPhase::Done) {
            m_hoverTargets[player].reset();
            continue;
        }
        const bool active = moved || input.pointerPressed || rightClick || input.pointerScroll != 0;
        const auto* target = m_pointerTargets.at(*input.pointer, [&](const auto& shown) {
            return shown.control.seat == lane.member.player && shown.control.phase == lane.phase;
        });
        if (!active) {
            if (target == nullptr || m_hoverTargets[player] != target->control) {
                m_hoverTargets[player].reset();
            }
            continue;
        }
        if (lane.phase == ShopPhase::Shopping && input.pointerScroll != 0) {
            input.up = input.pointerScroll > 0;
            input.down = input.pointerScroll < 0;
            m_hoverTargets[player].reset();
            continue;
        }
        if (target == nullptr) {
            m_hoverTargets[player].reset();
            continue;
        }
        const ShopControl& hit = target->control;
        m_hoverTargets[player] = hit;
        switch (hit.action) {
        case PointerAction::Buy:
        case PointerAction::Sell: {
            const auto& catalog = m_session.catalog().items();
            const bool selectable = hit.row < catalog.size() && lane.selectable(catalog[hit.row]);
            bool focused = false;
            if (focus != nullptr) {
                if (selectable && lane.phase == ShopPhase::Shopping) {
                    (*focus)[player] = static_cast<s32>(hit.row);
                    focused = true;
                }
            } else {
                focused = m_session.focus(lane.member.player, hit.row);
            }
            // The cursor's own row is pressed where it stands, though the mouse could not move
            // the cursor to it (a trade in place can leave it on a row it can neither buy nor
            // sell): the session refuses what cannot be traded, as it does a key's press. Online
            // it goes without a row, under the cursor its presser saw.
            focused = focused || (lane.phase == ShopPhase::Shopping && hit.row == lane.cursor &&
                                  hit.row < catalog.size());
            if (focused && !waiting[player]) {
                input.back =
                    (rightClick || (input.pointerPressed && hit.action == PointerAction::Sell));
                input.select = input.pointerPressed && !input.back;
                // A look that trades sideways draws its right and left: a press on either trades
                // as they do. Its way out still leaves.
                input.tradeInPlace = (input.select || input.back) && m_look != nullptr &&
                                     m_look->tradesSideways() &&
                                     catalog[hit.row].type != ShopItem::kExit;
            }
            break;
        }
        case PointerAction::Previous: input.up = input.pointerPressed; break;
        case PointerAction::Next: input.down = input.pointerPressed; break;
        case PointerAction::Continue: input.select = input.pointerPressed; break;
        }
    }
}
void AfterLevelScene::updateTallySound() {
    if (m_services->sounds == nullptr) {
        return;
    }
    const bool growing = std::ranges::any_of(m_session.lanes(), [](const ShopLane& lane) {
        return lane.phase == ShopPhase::Tally && !lane.tally.finished();
    });
    // One shared realm-specific loop, not a new voice per pile or player.
    if (!growing) {
        if (m_tallySound != kNoSound) {
            m_services->sounds->stop(m_tallySound);
            m_tallySound = kNoSound;
        }
    } else if (!m_tallySilent && !m_services->sounds->isPlaying(m_tallySound)) {
        const auto own = askLookSounds(
            [&](ShopSounds& look) { return look.startTallyLoop(*m_services->sounds); });
        if (own.has_value()) {
            m_tallySound = *own;
            m_tallySilent = *own == kNoSound;
            return;
        }
        if (!m_tallyCue.has_value()) {
            return;
        }
        try {
            m_tallySound = m_services->sounds->play(m_musicBank.sequence(*m_tallyCue));
        } catch (const std::exception& e) {
            log::warn("Shop tally audio: {}", e.what());
            m_tallyCue.reset();
        }
    }
}
} // namespace gdl::game
