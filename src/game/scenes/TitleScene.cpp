#include "game/scenes/TitleScene.h"

#include <algorithm>
#include <exception>
#include <format>
#include <memory>
#include <optional>
#include <utility>

#include "engine/audio/SoundClip.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "game/audio/LevelSoundtracks.h"
#include "game/config/GameConfig.h"
#include "game/menu/MainMenuFactory.h"
#include "game/widgets/TextHighlight.h"

namespace gdl::game {

namespace {

constexpr std::string_view kStaticDirectory = "STATIC";
constexpr std::string_view kPowerupDirectory = "POWERUPS";
constexpr std::string_view kArrowTree = "ICON_ARROW";
constexpr std::string_view kFontFile = "fonts/font32.json";
constexpr std::string_view kCommonSounds = "audio/COMMON";
constexpr std::string_view kSelectSounds = "audio/SELECT";
constexpr std::string_view kSoundMove = "S_OPTMENUMOVVRT";
constexpr std::string_view kSoundSelect = "S_OPTMENUSEL";
constexpr std::string_view kSoundScroll = "S_OPTMENUSCROLL";
constexpr std::string_view kSoundMusic = "S_SELECTMUS";
constexpr std::string_view kFireRingTexture = "GREENCIRCTRANS";
constexpr std::string_view kFireMaskTexture = "GREENCIRCTRANSM";
constexpr std::string_view kScrollTexture = "SCROLL_A";
constexpr s32 kTextY = 320;
constexpr s32 kTextCenterX = -256;
constexpr s32 kGlowTextRadius = 40;
constexpr s32 kGlowTextHold = 5;
constexpr s32 kFullAlpha = 255;
constexpr s32 kGlowHideThreshold = 8;
constexpr s32 kLoadingFadeSlope = 2;
constexpr s32 kMenuStart = 11;
constexpr s32 kMenuOptions = 12;
constexpr s32 kMenuNetplay = 13;
constexpr s32 kMenuLocal = 14;
constexpr s32 kMenuQuit = 15;
constexpr s32 kMenuCustom = 16;
constexpr s32 kConfirmYes = 1;
constexpr usize kQuitRow = 2; ///< where Quit to Desktop stands in the title menu
constexpr Rect kOptionsBurnArea{290.0f, 142.0f, 224.0f, 172.0f};
constexpr Color kGlowColor = Color::rgba(130, 0, 234);

/** Fills the first "{}" in a text-table entry, e.g. "Player {}" with the player number. */
std::string fillPlaceholder(std::string_view pattern, s32 value) {
    std::string out(pattern);
    const auto slot = out.find("{}");
    if (slot != std::string::npos) {
        out.replace(slot, 2, std::to_string(value));
    }
    return out;
}

} // namespace

std::string_view TitleScene::text(std::string_view id) const {
    return m_services->strings != nullptr ? m_services->strings->get(id) : id;
}

bool TitleScene::open(RenderDevice& device, const GameServices& services, LiveSettings* settings) {
    close();
    m_services = &services;
    m_liveSettings = settings;
    m_screen = MenuScreen{};
    if (m_services->config != nullptr) {
        m_screen.width = static_cast<s32>(m_services->config->display.virtualWidth);
        m_screen.height = static_cast<s32>(m_services->config->display.virtualHeight);
        m_screen.horizontalFov = m_services->config->horizontalFovRadians();
        m_tickRate = static_cast<s32>(m_services->config->timing.tickRate);
    }
    try {
        if (!loadResources(device, m_services->unpackedRoot)) {
            return false;
        }
    } catch (const std::exception& e) {
        log::warn("Title screen: {}", e.what());
        m_darkLegacy.release();
        m_staticTextures.releaseTextures();
        return false;
    }
    m_device = &device;
    // With Dark Legacy's chosen nothing is looked for, so the base game never waits on an
    // expansion's files.
    m_backdrop.open(m_services->titleBackdrops, configuredBackdrop(), device);
    m_open = true;
    m_ticks.reset();
    m_time = 0;
    m_idle = kIdleTicks;
    m_loadingTimer = 0;
    m_glowOpacity = 0;
    m_glowFaded = false;
    m_logoSetAside = false;
    loadSounds(m_services->unpackedRoot);
    loadArrow(device, m_services->unpackedRoot);
    loadFireFrames(device);
    startMusic();
    return true;
}

void TitleScene::close() {
    if (m_backdrop.holding() && m_device != nullptr) {
        // Its last frame may still be drawing: direct backends keep no lease on its pictures.
        m_device->waitIdle();
    }
    m_backdrop.close();
    m_music.stop(m_services->sounds);
    m_campaigns.close();
    m_titleMenu.close();
    m_startMenu = false;
    m_quitConfirm = false;
    m_optionsMenu.close();
    m_optionsMenu = SettingsMenu{};
    m_fire.reset();
    m_fireMasks.clear();
    m_fireRing.clear();
    m_scrollImage = nullptr;
    m_darkLegacy.release();
    m_staticTextures.releaseTextures();
    m_powerupTextures.releaseTextures();
    m_arrow = ModelSprite{};
    m_menuTextures = MenuTextures{};
    m_text.setFont(nullptr, nullptr);
    m_device = nullptr;
    m_open = false;
}

bool TitleScene::loadResources(RenderDevice& device, const std::filesystem::path& unpackedRoot) {
    // Dark Legacy's backdrop is loaded whatever the settings chose, so that another one that
    // cannot be drawn falls back to it at once.
    if (!m_darkLegacy.load(device, unpackedRoot)) {
        return false;
    }
    if (!m_staticTextures.load(unpackedRoot / kStaticDirectory)) {
        log::warn("Title screen: unpacked textures not found under {} (run gdlunpack)",
                  paths::utf8(unpackedRoot));
        return false;
    }
    if (!m_font32.load(unpackedRoot / kFontFile, kFont32SpaceWidth)) {
        return false;
    }

    m_device = &device;
    m_menuTextures.font = staticTexture("FONT32");
    if (m_menuTextures.font == nullptr) {
        log::warn("Title screen: texture FONT32 is missing");
        return false;
    }
    m_menuTextures.glow = staticTexture("FONT32_GLOW");
    m_menuTextures.parchment = staticTexture("FONT32_PARCH");
    m_menuTextures.arrows = staticTexture("ARROWS");
    for (usize i = 0; i < AudioSlider::kTextures.size(); ++i) {
        m_menuTextures.audioSlider.textures[i] = staticTexture(AudioSlider::kTextures[i]);
    }
    for (usize i = 0; i < m_menuTextures.garamond.size(); ++i) {
        m_menuTextures.garamond[i] = staticTexture(std::format("FONT32GAR{}", i));
    }
    m_menuTextures.backdrop = staticTexture(kScrollTexture);
    for (usize i = 0; i < m_menuTextures.burn.size(); ++i) {
        m_menuTextures.burn[i] = staticTexture("LOGO_BURN1", static_cast<u32>(i));
    }
    m_text.setFont(&m_font32, m_menuTextures.font);
    return true;
}

void TitleScene::loadSounds(const std::filesystem::path& unpackedRoot) {
    if (m_services->sounds == nullptr) {
        return;
    }
    if (!m_commonSounds.load(unpackedRoot / kCommonSounds) ||
        !m_selectSounds.load(unpackedRoot / kSelectSounds)) {
        log::warn("Title screen: unpacked sound banks not found under {}",
                  paths::utf8(unpackedRoot));
    }
}

void TitleScene::loadArrow(RenderDevice& device, const std::filesystem::path& unpackedRoot) {
    m_arrow = ModelSprite{};
    const std::filesystem::path directory = unpackedRoot / kPowerupDirectory;
    if (!m_powerupTextures.load(directory) || !m_powerupModels.load(directory) ||
        !m_powerupTrees.load(directory)) {
        log::warn("Title screen: unpacked POWERUPS archive not found; using the flat arrow");
        return;
    }
    const auto tree = m_powerupTrees.find(kArrowTree);
    if (!tree.has_value() ||
        !m_arrow.bind(m_powerupTrees.tree(*tree), m_powerupModels, m_powerupTextures, device)) {
        return;
    }
    m_menuTextures.icon = &m_arrow;
}

/** The burn effect's frames: the flame ring and the cut-out mask follow their base entries. */
void TitleScene::loadFireFrames(RenderDevice& device) {
    m_fireMasks.clear();
    m_fireRing.clear();
    m_scrollImage = nullptr;
    const auto ring = m_staticTextures.find(kFireRingTexture);
    const auto mask = m_staticTextures.find(kFireMaskTexture);
    const auto scroll = m_staticTextures.find(kScrollTexture);
    if (!ring.has_value() || !mask.has_value() || !scroll.has_value()) {
        log::warn("Title screen: burn effect textures are missing");
        return;
    }
    const auto frames = static_cast<u32>(BurnDialogueScroll::kFrameCount);
    try {
        for (u32 i = 1; i <= frames && *ring + i < m_staticTextures.size(); ++i) {
            m_fireRing.push_back(&m_staticTextures.texture(device, *ring + i));
        }
        for (u32 i = 1; i <= frames && *mask + i < m_staticTextures.size(); ++i) {
            m_fireMasks.push_back(&m_staticTextures.image(*mask + i));
        }
        m_scrollImage = &m_staticTextures.image(*scroll);
    } catch (const std::exception& e) {
        log::warn("Title screen: burn effect frames: {}", e.what());
        m_fireMasks.clear();
        m_fireRing.clear();
        m_scrollImage = nullptr;
    }
}

const Texture* TitleScene::staticTexture(std::string_view name, u32 frame) {
    const auto index = m_staticTextures.find(name);
    if (!index.has_value() || *index + frame >= m_staticTextures.size()) {
        return nullptr;
    }
    return &m_staticTextures.texture(*m_device, *index + frame);
}

void TitleScene::startMusic() {
    if (m_services->sounds == nullptr) {
        return;
    }
    std::optional<SoundSequence> own;
    if (m_selectSounds.loaded()) {
        if (const auto index = m_selectSounds.find(kSoundMusic)) {
            try {
                own = m_selectSounds.sequence(*index);
            } catch (const std::exception& e) {
                log::warn("Title screen: cannot play {}: {}", kSoundMusic, e.what());
            }
        }
    }
    // The others are opened, and their openings decoded, now, so that no press pays for it, and
    // wait for the menu.
    std::vector<MenuMusic::Track> others = openSoundtracks();
    try {
        m_music.prepare(*m_services->sounds, own ? &*own : nullptr, std::move(others),
                        configuredSoundtrack());
    } catch (const std::exception& e) {
        log::warn("Title screen: cannot play its music: {}", e.what());
    }
}

void TitleScene::joinMenuMusic() {
    if (m_services->sounds == nullptr) {
        return;
    }
    try {
        m_music.join(*m_services->sounds);
    } catch (const std::exception& e) {
        log::warn("Title screen: cannot play its music: {}", e.what());
    }
}

void TitleScene::partMenuMusic() {
    if (m_services->sounds == nullptr) {
        return;
    }
    try {
        m_music.part(*m_services->sounds);
    } catch (const std::exception& e) {
        log::warn("Title screen: cannot stop its music: {}", e.what());
    }
}

std::vector<MenuMusic::Track> TitleScene::openSoundtracks() {
    std::vector<MenuMusic::Track> tracks;
    LevelSoundtracks* soundtracks = m_services->soundtracks;
    if (soundtracks == nullptr) {
        return tracks;
    }
    try {
        for (SoundtrackOffer& offer : soundtracks->titleOffers()) {
            // Music that would not open is offered without its track from then on
            // (MenuSoundtracks), so an attract loop left running asks for it no more.
            if (!offer.usable()) {
                continue;
            }
            std::shared_ptr<StreamSource> stream;
            try {
                stream = soundtracks->openTitle(offer.id);
            } catch (const std::exception& e) {
                log::warn("Title screen: the {} main menu music: {}", offer.id, e.what());
            }
            if (stream != nullptr) {
                tracks.push_back({.id = std::move(offer.id), .stream = std::move(stream)});
            }
        }
    } catch (const std::exception& e) {
        log::warn("Title screen: the soundtracks' main menu music could not be looked for: {}",
                  e.what());
    }
    return tracks;
}

void TitleScene::playMenuSound(std::string_view name) {
    if (m_services->sounds == nullptr || !m_commonSounds.loaded()) {
        return;
    }
    const auto index = m_commonSounds.find(name);
    if (!index.has_value()) {
        return;
    }
    try {
        m_services->sounds->play(m_commonSounds.sequence(*index), 1.0f, SoundCategory::Effects);
    } catch (const std::exception& e) {
        log::warn("Title screen: cannot play {}: {}", name, e.what());
    }
}

bool TitleScene::musicPlaying() const {
    const SoundHandle heard = m_music.heardHandle();
    return m_services->sounds != nullptr && heard != kNoSound &&
           m_services->sounds->isPlaying(heard);
}

void TitleScene::releaseMusic() {
    if (m_services->sounds != nullptr) {
        m_music.handOver(*m_services->sounds);
    } else {
        m_music.stop(nullptr);
    }
}

TitleOutcome TitleScene::update(f64 deltaSeconds, const MenuInput& input) {
    return step(m_ticks.take(deltaSeconds, m_tickRate), input);
}

TitleOutcome TitleScene::step(s32 ticks, const MenuInput& rawInput) {
    if (!m_open) {
        return TitleOutcome::Running;
    }
    // The backdrop changes only here, between ticks, once the device has finished the frames
    // that may still draw the one let go: a choice made in the options shows at the next step.
    const std::string_view backdrop = configuredBackdrop();
    if (m_backdrop.unsettled(backdrop)) {
        m_device->waitIdle();
        m_backdrop.settle(backdrop, *m_device);
    }
    // So is the soundtrack heard, which changes nothing but the voices' volumes.
    if (m_services->sounds != nullptr) {
        m_music.choose(*m_services->sounds, configuredSoundtrack());
    }
    m_time += ticks;
    m_glowOpacity = static_cast<u8>(std::min(kFullAlpha, m_time * kFullAlpha / kGlowFadeInTicks));
    m_glowFaded = false;
    m_logoSetAside = false;

    // While the scroll burns the original blanks the controls, so nothing reacts to input.
    const bool burning = m_fire.active();
    m_fire.step(ticks);
    const MenuInput input = burning ? MenuInput{} : mapMenuPointer(rawInput, m_pointerTransform);

    if (m_loadingTimer > 0) {
        m_loadingTimer = std::max(0, m_loadingTimer - ticks);
        m_glowOpacity = static_cast<u8>(std::min(kFullAlpha, m_loadingTimer * kLoadingFadeSlope));
        m_glowFaded = m_glowOpacity < kGlowHideThreshold;
        return m_loadingTimer == 0 ? TitleOutcome::StartGame : TitleOutcome::Running;
    }

    if (m_optionsMenu.isOpen()) {
        const MenuEvent event = m_optionsMenu.update(input, ticks);
        if (!m_optionsMenu.audioSample().empty()) {
            playMenuSound(m_optionsMenu.audioSample());
        }
        if (event.action == MenuAction::Back) {
            closeOptionsMenu();
        } else if (event.action == MenuAction::Choice) {
            playMenuSound(kSoundSelect);
        } else if (event.action == MenuAction::Moved) {
            playMenuSound(kSoundMove);
        }
        m_logoSetAside = true;
        m_idle = kIdleTicks;
        return TitleOutcome::Running;
    }
    if (m_fire.active()) {
        m_logoSetAside = true;
        m_idle = kIdleTicks;
        return TitleOutcome::Running;
    }

    if (m_titleMenu.isOpen()) {
        // Escape backs out of the menu as Back does: out of the question, the start page, then the
        // menu itself. It never quits; only the question's Yes does.
        MenuInput menuInput = input;
        menuInput.back |= input.escape;
        if (m_campaigns.busy()) {
            if (m_campaigns.poll(ticks)) {
                m_titleMenu.close();
                m_loadingTimer = kLoadingTicks;
            }
            m_idle = kIdleTicks;
            return TitleOutcome::Running;
        }
        const MenuEvent event = m_titleMenu.update(menuInput, ticks);
        if (m_campaigns.active()) {
            if (m_campaigns.step(event, menuInput)) {
                const auto row = m_campaigns.returnRow();
                m_campaigns.close();
                openTitleMenu(true);
                m_titleMenu.focus(row);
            }
            if (event.action == MenuAction::Moved) {
                playMenuSound(kSoundMove);
            }
            m_idle = kIdleTicks;
            return TitleOutcome::Running;
        }
        if (m_quitConfirm) {
            // Asked, the player quits with Yes; No or backing out returns to the menu.
            if (event.action == MenuAction::Choice && event.code == kConfirmYes) {
                return TitleOutcome::Quit;
            }
            if (event.action == MenuAction::Choice || event.action == MenuAction::Back) {
                playMenuSound(kSoundSelect);
                openTitleMenu();
                m_titleMenu.focus(kQuitRow);
            } else if (event.action == MenuAction::Moved) {
                playMenuSound(kSoundMove);
            }
            m_idle = kIdleTicks;
            return TitleOutcome::Running;
        }
        if (event.action == MenuAction::Choice && event.code == kMenuStart) {
            playMenuSound(kSoundSelect);
            openTitleMenu(true);
        } else if (event.action == MenuAction::Choice && event.code == kMenuQuit) {
            playMenuSound(kSoundSelect);
            openQuitConfirm();
        } else if (event.action == MenuAction::Choice && event.code == kMenuCustom) {
            playMenuSound(kSoundSelect);
            m_campaigns.open(*m_services, m_titleMenu, m_text, m_screen, *m_device);
        } else if (event.action == MenuAction::Choice && event.code == kMenuLocal) {
            if (m_services->levels && m_services->config) {
                m_campaigns.open(*m_services, m_titleMenu, m_text, m_screen, *m_device, true);
                if (m_campaigns.active()) {
                    m_idle = kIdleTicks;
                    return TitleOutcome::Running;
                }
            }
            m_titleMenu.close();
            m_loadingTimer = kLoadingTicks;
        } else if (event.action == MenuAction::Choice && event.code == kMenuNetplay) {
            return TitleOutcome::Netplay;
        } else if (event.action == MenuAction::Choice && event.code == kMenuOptions) {
            playMenuSound(kSoundSelect);
            openOptionsMenu();
        } else if (event.action == MenuAction::Back) {
            if (m_startMenu) {
                openTitleMenu();
            } else {
                // Back to "Press Start": the other soundtracks' music waits again, from its start,
                // and only Dark Legacy's plays, heard when it is the one chosen.
                m_titleMenu.close();
                partMenuMusic();
            }
        } else if (event.action == MenuAction::Moved) {
            playMenuSound(kSoundMove);
        }
        m_idle = kIdleTicks;
        return TitleOutcome::Running;
    }

    if (input.start || input.select || input.pointerPressed) {
        playMenuSound(kSoundSelect);
        openTitleMenu();
        joinMenuMusic();
        m_idle = kIdleTicks;
        return TitleOutcome::Running;
    }

    m_idle -= ticks;
    if (m_idle < kIdleFadeTicks) {
        m_glowOpacity = static_cast<u8>(std::max(0, m_idle) * kFullAlpha / kIdleFadeTicks);
    }
    return m_idle <= 0 ? TitleOutcome::TimedOut : TitleOutcome::Running;
}

void TitleScene::openTitleMenu(bool startMenu) {
    m_startMenu = startMenu;
    m_quitConfirm = false;
    std::vector<MainMenuEntry> entries;
    if (startMenu) {
        entries = {{std::string(text("menu.local")), kMenuLocal},
                   {std::string(text("menu.netplay")), kMenuNetplay}};
        if (m_services->levels && m_services->config) {
            entries.push_back({"Custom", kMenuCustom});
        }
    } else {
        entries = {{std::string(text("menu.start")), kMenuStart},
                   {std::string(text("menu.options")), kMenuOptions},
                   {std::string(text("menu.quit")), kMenuQuit}};
    }
    auto layout = MainMenuFactory::build(entries, m_text, m_screen);
    if (startMenu && entries.size() == 3) {
        layout.y -= 12;
    }
    m_titleMenu.open(layout, m_text, m_screen);
}

/** The retail yes/no parchment asks before the game quits to the desktop. */
void TitleScene::openQuitConfirm() {
    m_startMenu = false;
    m_quitConfirm = true;
    auto menu =
        MenuDefinition::confirmation(std::string(text("menu.areYouSure")),
                                     std::string(text("pause.no")), std::string(text("pause.yes")));
    menu.startSelects = true;
    m_titleMenu.open(menu, m_text, m_screen);
}

void TitleScene::openOptionsMenu() {
    m_optionsLanguage = m_services->strings != nullptr ? m_services->strings->language() : "";
    auto menu = MenuDefinition::parchment();
    menu.title = std::string(text("menu.options"));
    menu.fades = true;
    menu.garamondIntro = true;
    menu.playerLabel = fillPlaceholder(text("menu.player"), 1);
    menu.backdrop = std::string(kScrollTexture);
    menu.backdropX = -1;
    menu.burn = "LOGO_BURN1";
    menu.burnArea = kOptionsBurnArea;
    m_optionsMenu.setMechanics(m_services->mechanics);
    m_optionsMenu.open(m_services->config != nullptr ? *m_services->config : GameConfig{},
                       m_services->strings, m_liveSettings, m_text, m_screen, menu,
                       SettingsMenu::Scope::Title);
}

/** Backing out hands the scroll to the burn effect while the text fades out. */
void TitleScene::closeOptionsMenu() {
    const bool canBurn = m_device != nullptr && m_scrollImage != nullptr && !m_fireMasks.empty() &&
                         !m_fireRing.empty();
    if (canBurn && m_fire.start(*m_device, m_optionsMenu.menu().backdropArea(), *m_scrollImage,
                                m_fireMasks, m_fireRing)) {
        m_optionsMenu.menu().releaseBackdrop();
        playMenuSound(kSoundScroll);
    }
    m_optionsMenu.close();
    // The title menu is written again in a language chosen while it waited.
    if (m_services->strings != nullptr && m_services->strings->language() != m_optionsLanguage &&
        m_titleMenu.isOpen()) {
        const auto selected = m_titleMenu.selection();
        openTitleMenu(m_startMenu);
        m_titleMenu.focus(static_cast<usize>(selected));
    }
}

void TitleScene::drawGlowText(s32 x, s32 y, std::string_view label) {
    TextHighlight::draw(m_canvas, m_text, x, y, label, 1.0f,
                        m_menuTextures.glow != nullptr ? m_menuTextures.glow : m_menuTextures.font,
                        pulseOpacity(m_time, kGlowTextRadius, kGlowTextHold), Color::white(),
                        OptionMenu::kGlowExpand);
}

std::string_view TitleScene::configuredBackdrop() const {
    return m_services->config != nullptr
               ? std::string_view{m_services->config->display.titleBackdrop}
               : kDarkLegacyTitleBackdrop;
}

std::string_view TitleScene::configuredSoundtrack() const {
    return m_services->config != nullptr
               ? m_services->config->audio.soundtrackFor(kDarkLegacySoundtrack)
               : kDarkLegacySoundtrack;
}

TitleBackdropView TitleScene::backdropView() const {
    return {.time = m_time,
            .tickRate = m_tickRate,
            .logoOpacity = m_glowFaded ? u8{0} : m_glowOpacity,
            .logoHidden = m_logoSetAside || m_campaigns.active(),
            .optionsOpen = m_optionsMenu.isOpen() && !m_optionsMenu.menu().closing()};
}

void TitleScene::render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth,
                        f32 frameHeight) {
    if (!m_open) {
        return;
    }
    m_fire.prepare(device);
    m_backdrop.run(m_darkLegacy, [&](TitleBackdrop& backdrop) { backdrop.prepare(device); });
    m_pointerTransform =
        makeVirtualScreenTransform(frameProjection, static_cast<f32>(m_screen.width),
                                   static_cast<f32>(m_screen.height), frameWidth, frameHeight);
    const TitleBackdropView view = backdropView();
    // What stands in depth comes before the canvas, whose 2D layers stand in front of it. A
    // backdrop that throws is retired before it says it covered the frame.
    const TitleBackdropScene scene{.device = device,
                                   .frameProjection = frameProjection,
                                   .frameWidth = frameWidth,
                                   .frameHeight = frameHeight,
                                   .screen = m_pointerTransform};
    bool covered = false;
    m_backdrop.run(m_darkLegacy,
                   [&](TitleBackdrop& backdrop) { covered = backdrop.drawScene(scene, view); });
    m_canvas.begin(device, m_pointerTransform);
    if (!covered) {
        m_canvas.fillScreen(Color::black());
    }
    TitleBackdropFrame frame{.canvas = m_canvas, .device = device};
    if (!m_backdrop.run(m_darkLegacy,
                        [&](TitleBackdrop& backdrop) { backdrop.draw(frame, view); })) {
        // Retired as it drew: black over whatever it left, then Dark Legacy's, in this frame.
        m_canvas.fillScreen(Color::black());
        m_darkLegacy.draw(frame, view);
    }
    if (m_loadingTimer > 0) {
        drawGlowText(kTextCenterX, kTextY, text("title.loading"));
    } else if (!m_titleMenu.isOpen() && !m_optionsMenu.isOpen() && !m_fire.active()) {
        drawGlowText(kTextCenterX, kTextY, text("title.pressStart"));
    }
    m_fire.draw(m_canvas);
    if (m_optionsMenu.isOpen()) {
        m_optionsMenu.draw(m_canvas, m_text, m_menuTextures);
    } else if (m_titleMenu.isOpen()) {
        if (m_campaigns.active() && m_menuTextures.backdrop) {
            const auto paper = MenuDefinition::parchment();
            const f32 width = static_cast<f32>(paper.backdropWidth);
            m_canvas.draw(*m_menuTextures.backdrop,
                          {(static_cast<f32>(m_screen.width) - width) / 2.0f,
                           static_cast<f32>(paper.backdropY), width,
                           static_cast<f32>(paper.backdropHeight)});
        }
        m_campaigns.preview(m_canvas);
        if (!m_campaigns.busy()) {
            m_titleMenu.draw(m_canvas, m_text, m_menuTextures);
        }
    }
    m_canvas.end();
}

} // namespace gdl::game
