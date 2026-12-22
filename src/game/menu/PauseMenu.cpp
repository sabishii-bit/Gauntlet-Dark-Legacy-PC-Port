#include "game/menu/PauseMenu.h"

#include <algorithm>
#include <exception>
#include <format>
#include <string_view>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/level/LevelWorld.h"
#include "game/menu/SettingsRows.h"
#include "game/widgets/MenuFont.h"

namespace gdl::game {
namespace {
constexpr s32 kOptionsCode = 3; ///< Settings, which opens the settings menu
constexpr s32 kQuitLevelCode = 4;
constexpr s32 kManageCode = 5;
constexpr s32 kShopCode = 6;
constexpr s32 kInventoryCode = 7;
constexpr s32 kQuitDesktopCode = 8;
constexpr s32 kReturnMainMenuCode = 9;
constexpr s32 kQuitGameCode = 10; ///< Quit Game, or an online game's Leave Game
constexpr s32 kCopyInvitationCode = 11;
constexpr s32 kConfirmYes = 1;
constexpr s32 kAbortNoRow = 1; ///< Abort Level? lists Yes over No and opens on No
constexpr std::string_view kSealTexture = "LOGO_BURN1";
constexpr Rect kSealArea{290, 142, 224, 172};
} // namespace
PauseMenu::~PauseMenu() {
    stopSounds();
}

std::string PauseMenu::text(std::string_view id) const {
    return std::string(m_services->strings != nullptr ? m_services->strings->get(id) : id);
}
bool PauseMenu::open(RenderDevice& device, const GameServices& services,
                     std::span<const PartyMember> party, s32 player, LiveSettings* settings,
                     const LevelWorld* level) {
    close();
    m_room.reset();
    m_shopAvailable = false;
    m_host = false;
    m_canInvite = false;
    m_party.assign(party.begin(), party.end());
    if (std::ranges::none_of(party,
                             [player](const auto& member) { return member.player == player; })) {
        return false;
    }
    return begin(device, services, player, settings, level);
}
bool PauseMenu::openOnline(RenderDevice& device, const GameServices& services,
                           const OnlineOpen& online, LiveSettings* settings,
                           const LevelWorld* level) {
    close();
    m_room =
        SettingsMenu::Room{.controlsPlayer = online.controlsPlayer, .keyboard = online.keyboard};
    m_shopAvailable = online.canShop;
    m_host = online.host;
    m_canInvite = online.canInvite;
    return begin(device, services, online.seat, settings, level);
}
bool PauseMenu::begin(RenderDevice& device, const GameServices& services, s32 player,
                      LiveSettings* settings, const LevelWorld* level) {
    m_services = &services;
    m_liveSettings = settings;
    m_device = &device;
    m_player = player;
    m_inTower = inTower(level);
    m_inImportedTower = level != nullptr && level->isImportedTower();
    m_inSecretWorld = level != nullptr && level->ref().isSecret();
    const auto config = services.config != nullptr ? *services.config : GameConfig{};
    m_screen = {static_cast<s32>(config.display.virtualWidth),
                static_cast<s32>(config.display.virtualHeight), config.horizontalFovRadians()};
    try {
        if (!loadArt(device)) {
            return false;
        }
        showMain();
        m_open = true;
        playSound("S_OPTMENUSEL");
        return true;
    } catch (const std::exception& e) {
        log::warn("Pause menu: {}", e.what());
        close();
        return false;
    }
}
bool PauseMenu::loadArt(RenderDevice& device) {
    if (m_preloaded && m_artRoot == m_services->unpackedRoot) {
        return true;
    }
    ++m_artLoads;
    const auto& root = m_services->unpackedRoot;
    if (!m_textures.load(root / "STATIC") || !loadMenuFont(m_font, root, 16)) {
        return false;
    }
    const auto font = m_textures.find("FONT32");
    if (!font) {
        return false;
    }
    m_art.font = &m_textures.texture(device, *font);
    for (usize i = 0; i < AudioSlider::kTextures.size(); ++i) {
        if (const auto image = m_textures.find(AudioSlider::kTextures[i])) {
            m_art.audioSlider.textures[i] = &m_textures.texture(device, *image);
        }
    }
    m_text.setFont(&m_font, m_art.font);
    if (const auto scroll = m_textures.find("SCROLL_A")) {
        m_art.backdrop = &m_textures.texture(device, *scroll);
    }
    if (const auto glow = m_textures.find("FONT32_GLOW")) {
        m_art.glow = &m_textures.texture(device, *glow);
    }
    if (const auto parchment = m_textures.find("FONT32_PARCH")) {
        m_art.parchment = &m_textures.texture(device, *parchment);
    }
    loadDecorations(device);
    loadFireFrames(device);
    if (m_services->sounds != nullptr) {
        m_commonSounds.load(root / "audio/COMMON");
    }
    m_artRoot = root;
    return true;
}
bool PauseMenu::preload(RenderDevice& device, const GameServices& services) {
    if (m_preloaded || m_open) {
        return m_preloaded;
    }
    m_services = &services;
    try {
        if (loadArt(device)) {
            m_preloaded = true;
            return true;
        }
    } catch (const std::exception& e) {
        log::warn("Pause menu: {}", e.what());
    }
    dropArt();
    return false;
}
void PauseMenu::releaseArt() {
    m_preloaded = false;
    close();
}
void PauseMenu::close() {
    stopSounds();
    m_settings.close();
    m_open = false;
    m_ticks.reset();
    m_pendingOutcome = PauseOutcome::Running;
    m_fire.reset();
    m_device = nullptr;
    m_menu = OptionMenu{};
    m_settings = SettingsMenu{};
    m_party.clear();
    if (!m_preloaded) {
        dropArt();
    }
}
void PauseMenu::dropArt() {
    m_fireMasks.clear();
    m_fireRing.clear();
    m_scrollImage = nullptr;
    m_art = MenuTextures{};
    m_text.setFont(nullptr, nullptr);
    m_textures.releaseTextures();
    m_powerupTextures.releaseTextures();
    m_arrow = ModelSprite{};
}
void PauseMenu::loadDecorations(RenderDevice& device) {
    if (const auto arrows = m_textures.find("ARROWS")) {
        m_art.arrows = &m_textures.texture(device, *arrows);
    }
    if (const auto seal = m_textures.find(kSealTexture);
        seal && m_textures.size() - *seal >= m_art.burn.size()) {
        for (usize frame = 0; frame < m_art.burn.size(); ++frame) {
            m_art.burn[frame] = &m_textures.texture(device, *seal + static_cast<u32>(frame));
        }
    }
    const auto directory = m_services->unpackedRoot / "POWERUPS";
    if (m_powerupTextures.load(directory) && m_powerupModels.load(directory) &&
        m_powerupTrees.load(directory)) {
        if (const auto tree = m_powerupTrees.find("ICON_ARROW");
            tree &&
            m_arrow.bind(m_powerupTrees.tree(*tree), m_powerupModels, m_powerupTextures, device)) {
            m_art.icon = &m_arrow;
        }
    }
}
void PauseMenu::playSound(std::string_view name) {
    if (m_services->sounds == nullptr || !m_commonSounds.loaded()) {
        return;
    }
    const auto index = m_commonSounds.find(name);
    if (!index) {
        return;
    }
    try {
        std::erase_if(m_soundHandles,
                      [&](SoundHandle handle) { return !m_services->sounds->isPlaying(handle); });
        const auto handle =
            m_services->sounds->play(m_commonSounds.sequence(*index), 1, SoundCategory::Effects);
        if (handle != kNoSound) {
            m_soundHandles.push_back(handle);
        }
    } catch (const std::exception& error) {
        log::warn("Pause menu sound {}: {}", name, error.what());
    }
}

void PauseMenu::stopSounds() {
    // Queued sequences borrow COMMON's samples. Stop only this menu's voices before reloading
    // or destroying its bank.
    if (m_services->sounds != nullptr) {
        for (const auto handle : m_soundHandles) {
            m_services->sounds->stop(handle);
        }
    }
    m_soundHandles.clear();
}

void PauseMenu::loadFireFrames(RenderDevice& device) {
    const auto ring = m_textures.find("GREENCIRCTRANS");
    const auto mask = m_textures.find("GREENCIRCTRANSM");
    const auto scroll = m_textures.find("SCROLL_A");
    constexpr auto kFrames = static_cast<u32>(BurnDialogueScroll::kFrameCount);
    if (!ring || !mask || !scroll || m_textures.size() - *ring <= kFrames ||
        m_textures.size() - *mask <= kFrames) {
        log::warn("Pause menu: scroll dismissal textures are missing");
        return;
    }
    for (u32 frame = 1; frame <= kFrames; ++frame) {
        m_fireRing.push_back(&m_textures.texture(device, *ring + frame));
        m_fireMasks.push_back(&m_textures.image(*mask + frame));
    }
    m_scrollImage = &m_textures.image(*scroll);
}

PauseOutcome PauseMenu::dismiss(PauseOutcome outcome) {
    if (m_device == nullptr || m_scrollImage == nullptr ||
        !m_fire.start(*m_device, m_menu.backdropArea(), *m_scrollImage, m_fireMasks, m_fireRing)) {
        return outcome;
    }
    m_pendingOutcome = outcome;
    m_menu.releaseBackdrop();
    m_menu.closeWithFade();
    playSound("S_OPTMENUSCROLL");
    return PauseOutcome::Running;
}

void PauseMenu::playMenuSound(const MenuEvent& event, bool horizontal) {
    if (event.action == MenuAction::Moved) {
        playSound(horizontal ? "S_OPTMENUMOVHRZ" : "S_OPTMENUMOVVRT");
    } else if (event.action == MenuAction::Choice) {
        playSound("S_OPTMENUSEL");
    } else if (event.action == MenuAction::Back) {
        playSound("S_OPTMENUEXIT");
    }
}
MenuDefinition PauseMenu::backdrop() const {
    auto menu = MenuDefinition::parchment();
    menu.backdropX = 16;
    menu.burn = kSealTexture;
    menu.burnArea = kSealArea;
    menu.playerLabel = std::format("{}: {}", text("files.player"), m_player + 1);
    return menu;
}
bool PauseMenu::showsMain() const {
    return m_open && m_page == Page::Main && m_pendingOutcome == PauseOutcome::Running;
}
void PauseMenu::showMain(s32 selection) {
    m_page = Page::Main;
    m_menu.open(mainPage(), m_text, m_screen, selection);
}
/** The main page with row `code` chosen again: back from a page it opened, as retail's menu
 * stack returns to the menu it left (end_optmenu), or rewritten for another level. */
void PauseMenu::showMainFrom(s32 code) {
    m_page = Page::Main;
    const auto menu = mainPage();
    const auto row = std::ranges::find(menu.items, code, &MenuItem::code);
    m_menu.open(menu, m_text, m_screen,
                row != menu.items.end() ? static_cast<s32>(row - menu.items.begin()) : 0);
}
MenuDefinition PauseMenu::mainPage() const {
    auto menu = backdrop();
    menu.title = text(m_inTower || m_inImportedTower ? "pause.tower" : "pause.game");
    menu.items = {{text("pause.settings"), kOptionsCode}};
    // The tower's menu manages the party and, through Quit Game, leaves for the main menu
    // or the desktop; a level's offers Quit Level, back to the tower, as the original does.
    // An imported game's tower has no level to quit either: it offers Quit Game as ours does,
    // without the base tower's party and shop pages. An online game's menu leaves out the party
    // and a level given up, which every player shares; its base tower's takes every player of
    // this machine to the shop.
    if (m_room) {
        if (m_inTower && !m_inImportedTower) {
            menu.items.push_back({text("pause.shop"), kShopCode, 0, m_shopAvailable});
        }
        if (m_host) {
            menu.items.push_back(
                {text("netplay.copyInvitation"), kCopyInvitationCode, 0, m_canInvite});
        }
        menu.items.push_back({text("netplay.leaveGame"), kQuitGameCode});
    } else if (m_inTower) {
        menu.items.push_back({text("pause.manage"), kManageCode});
        menu.items.push_back({text("pause.shop"), kShopCode});
        menu.items.push_back({text("pause.inventory"), kInventoryCode});
        menu.items.push_back({text("pause.quit"), kQuitGameCode});
    } else if (m_inImportedTower) {
        menu.items.push_back({text("pause.quit"), kQuitGameCode});
    } else {
        // The secret world cannot be quit (options.c 1462: OPT_QUITLEVEL greyed for world 12).
        menu.items.push_back({text("pause.quitLevel"), kQuitLevelCode, 0, !m_inSecretWorld});
    }
    // The rows keep to the parchment as the settings pages' on it do: a longer row shrinks the
    // column and its arrow.
    SettingsRows rows(menu, m_text, [this](std::string_view id) { return text(id); });
    rows.fit(menu.scale, m_screen.width);
    return menu;
}
/** The retail yes/no dialog (0x8011E8E0 "Abort Level?"): a small centred parchment fading
 * in, with only the title, Yes over No and No chosen as it opens (the user's order; retail
 * lists No first and opens on it, options.c 909-911). */
void PauseMenu::showQuitLevel() {
    m_page = Page::QuitLevel;
    auto dialog = MenuDefinition::confirmation(text("pause.abortConfirm"), text("pause.no"),
                                               text("pause.yes"));
    std::ranges::reverse(dialog.items);
    m_menu.open(dialog, m_text, m_screen, kAbortNoRow);
}
/** Quit Game's choice, on the dialog's parchment with no title (an online game's asks whether to
 * leave it): back to the main menu or out to the desktop, each taken at once. */
void PauseMenu::showQuitGame() {
    m_page = Page::QuitGame;
    auto menu =
        MenuDefinition::confirmation(m_room ? text("netplay.leaveTitle") : std::string{},
                                     text("pause.returnMainMenu"), text("menu.quitDesktop"));
    menu.items[0].code = kReturnMainMenuCode;
    menu.items[1].code = kQuitDesktopCode;
    m_menu.open(menu, m_text, m_screen);
}
PauseOutcome PauseMenu::update(f64 seconds, const MenuInput& rawInput) {
    if (!m_open) {
        return PauseOutcome::Running;
    }
    const auto input = mapMenuPointer(rawInput, m_pointerTransform);
    const auto rate = m_services->config != nullptr ? m_services->config->timing.tickRate
                                                    : TimingConfig{}.tickRate;
    const s32 ticks = m_ticks.take(seconds, rate);
    if (m_pendingOutcome != PauseOutcome::Running) {
        m_menu.update({}, ticks);
        m_fire.step(ticks);
        return m_fire.active() ? PauseOutcome::Running : m_pendingOutcome;
    }
    if (m_page == Page::Options) {
        const auto depth = m_settings.depth();
        const auto event = m_settings.update(input, ticks);
        playMenuSound(event, input.left || input.right);
        if (!m_settings.audioSample().empty()) {
            playSound(m_settings.audioSample());
        }
        // A step back within the settings, by Back or by choosing a Back row.
        if (event.action == MenuAction::None && m_settings.depth() < depth) {
            playSound("S_OPTMENUEXIT");
        }
        if (event.action == MenuAction::Back) {
            showMain();
        }
        return PauseOutcome::Running;
    }
    auto mapped = input;
    mapped.back |= input.escape;
    const auto event = m_menu.update(mapped, ticks);
    if (m_page == Page::Main &&
        (event.action == MenuAction::Back || (input.start && !input.select))) {
        // Resuming is not a submenu confirmation/back step: only the scroll
        // dismissal should sound, without the extra navigation ding.
        return dismiss(PauseOutcome::Resume);
    }
    playMenuSound(event, false);
    if (m_page == Page::QuitLevel) {
        if (event.action == MenuAction::Choice && event.code == kConfirmYes) {
            return dismiss(PauseOutcome::ReturnTower);
        }
        if (event.action == MenuAction::Back || event.action == MenuAction::Choice) {
            showMainFrom(kQuitLevelCode); // No, or a step back
        }
        return PauseOutcome::Running;
    }
    if (m_page == Page::QuitGame) {
        if (event.action == MenuAction::Choice && event.code == kReturnMainMenuCode) {
            return dismiss(PauseOutcome::Title);
        }
        if (event.action == MenuAction::Choice && event.code == kQuitDesktopCode) {
            return dismiss(PauseOutcome::Desktop);
        }
        if (event.action == MenuAction::Back) {
            showMainFrom(kQuitGameCode);
        }
        return PauseOutcome::Running;
    }
    if (event.action != MenuAction::Choice) {
        return PauseOutcome::Running;
    }
    if (event.code == kOptionsCode) {
        m_page = Page::Options;
        m_settings.setMechanics(m_services->mechanics);
        m_settings.setRoom(m_room);
        m_settings.open(m_services->config != nullptr ? *m_services->config : GameConfig{},
                        m_services->strings, m_liveSettings, m_text, m_screen, backdrop(),
                        m_inTower ? SettingsMenu::Scope::Tower : SettingsMenu::Scope::Level);
    } else if (event.code == kManageCode) {
        return PauseOutcome::Manage;
    } else if (event.code == kShopCode) {
        return PauseOutcome::Shop;
    } else if (event.code == kCopyInvitationCode && m_host && m_canInvite) {
        return PauseOutcome::CopyInvitation;
    } else if (event.code == kInventoryCode) {
        return PauseOutcome::Inventory;
    } else if (event.code == kQuitLevelCode) {
        showQuitLevel();
    } else if (event.code == kQuitGameCode) {
        showQuitGame();
    }
    return PauseOutcome::Running;
}
void PauseMenu::resume() {
    if (!m_open || m_pendingOutcome != PauseOutcome::Running) {
        return;
    }
    if (m_page == Page::Options) {
        m_settings.leave();
        m_page = Page::Main; // the main page burns away, as on a resume from it
    }
    if (dismiss(PauseOutcome::Resume) != PauseOutcome::Running) {
        m_pendingOutcome = PauseOutcome::Resume; // no art to burn: the next update resumes
    }
}
void PauseMenu::setShopAvailable(bool available) {
    if (available == m_shopAvailable) {
        return;
    }
    m_shopAvailable = available;
    if (m_room && showsMain()) {
        showMain(m_menu.selection());
    }
}
void PauseMenu::setInvitationAvailable(bool available) {
    if (!m_host || m_canInvite == available) {
        return;
    }
    m_canInvite = available;
    if (m_room && showsMain()) {
        showMain(m_menu.selection());
    }
}
void PauseMenu::followLevel(const LevelWorld* level) {
    const bool tower = inTower(level);
    const bool importedTower = level != nullptr && level->isImportedTower();
    const bool secret = level != nullptr && level->ref().isSecret();
    if (tower == m_inTower && importedTower == m_inImportedTower && secret == m_inSecretWorld) {
        return;
    }
    m_inTower = tower;
    m_inImportedTower = importedTower;
    m_inSecretWorld = secret;
    if (showsMain()) {
        const auto& rows = m_menu.definition().items;
        const auto chosen = static_cast<usize>(m_menu.selection());
        showMainFrom(chosen < rows.size() ? rows[chosen].code : kOptionsCode);
    }
}
bool PauseMenu::inTower(const LevelWorld* level) const {
    // Offline the menu without a level is the tower's. An online game is without one only
    // between its stages, in the shop or while the next loads, which are no tower.
    return level != nullptr ? level->isTower() : !m_room;
}
bool PauseMenu::askingToLeave() const {
    return m_room && m_open && m_page == Page::QuitGame &&
           m_pendingOutcome == PauseOutcome::Running;
}
bool PauseMenu::musicAudible() const {
    return m_open && m_page == Page::Options && m_settings.playsMusic();
}
void PauseMenu::prepare(RenderDevice& device) {
    if (m_open) {
        m_fire.prepare(device);
    }
}

void PauseMenu::render(RenderDevice& device, const Mat4& projection, f32 width, f32 height) {
    if (!m_open) {
        return;
    }
    const auto virtualWidth = static_cast<f32>(m_screen.width);
    const auto virtualHeight = static_cast<f32>(m_screen.height);
    m_pointerTransform =
        makeVirtualScreenTransform(projection, virtualWidth, virtualHeight, width, height);
    m_canvas.begin(device, m_pointerTransform);
    m_canvas.fillScreen(Color::rgba(0, 0, 0, 150));
    m_fire.draw(m_canvas);
    auto art = m_art;
    if (m_page == Page::QuitLevel || m_page == Page::QuitGame ||
        (m_page == Page::Options && !m_settings.showsSeal())) {
        art.burn.fill(nullptr);
    }
    if (m_page == Page::Options) {
        m_settings.draw(m_canvas, m_text, art);
    } else {
        m_menu.draw(m_canvas, m_text, art);
    }
    m_canvas.end();
}
} // namespace gdl::game
