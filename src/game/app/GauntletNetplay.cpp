#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <optional>
#include <string>

#include "engine/assets/StringTable.h"

#include "game/app/Gauntlet.h"
#include "game/app/OnlinePauseGate.h"
#include "game/online/TowerShopVisits.h"
#include "game/widgets/SceneInput.h"

namespace gdl::game {
namespace {
/** The asset check's refusal in `strings`' words; an entry that does not format reads as
 * written, then the refusal. */
std::string assetCheckFailed(const StringTable& strings, const std::string& error) {
    const auto pattern = strings.get("netplay.assets.failed");
    try {
        return std::vformat(pattern, std::make_format_args(error));
    } catch (const std::format_error&) {
        return std::format("{} {}", pattern, error);
    }
}
} // namespace
void Gauntlet::checkNativeTree() {
    m_nativeTree.start(m_options.unpackedDirectory,
                       GameConfig::userSettingsPath().parent_path() / NativeTreeCheck::kRecordFile);
}
void Gauntlet::connectNetplay() {
    setUpdateRate(60); // Shared native inputs advance at 60 Hz; video remains local.
    auto& ui = *m_netplay;
    ui.notice.clear();
    const auto check = m_nativeTree.poll();
    if (check != NativeTreeCheck::State::Ready) {
        // A check that failed or was dropped starts again; one still running carries on.
        if (check != NativeTreeCheck::State::Pending) {
            checkNativeTree();
        }
        if (!ui.waitingSince) {
            ui.waitingSince = std::chrono::steady_clock::now();
        }
        ui.view.status = m_strings.get("netplay.connecting");
        return;
    }
    ui.waitingSince.reset();
    ui.assetsForgotten = false;
    m_online = std::make_unique<OnlineRun>();
    if (!m_online->openLobby(renderDevice(), services(), onlineLinks(), ui.pendingInvitation,
                             m_version, m_nativeTree.digest(), ui.view.localPlayers)) {
        ui.notice = m_online->status();
        m_online.reset();
    }
}
void Gauntlet::leaveNetplay() {
    consoleSelect(std::nullopt);
    m_console.close();
    m_freeCamera.stop();
    resetConsoleFlights();
    window().holdCursor(false);
    m_select.close();
    m_pause.releaseArt();
    m_online.reset();
    updateOnlineSoundtrack();
    m_nativeTree.stop(); // an unfinished check would read the whole tree under offline play
    m_netplay.reset();
    m_onlineMenu = {};
    resetPlayInput();
    setUpdateRate(m_config.timing.tickRate);
    setMaxFrameRate(m_config.display.maxFrameRate);
    if (!m_title.isOpen()) {
        startTitleScreen();
    }
}
bool Gauntlet::openOnlineMenu(const SceneInput& sceneInput) {
    auto& ui = m_onlineMenu;
    std::array<OnlinePauseGate::Slot, kInputSlots> slots{};
    for (s32 slot = 0; slot < static_cast<s32>(kInputSlots); ++slot) {
        const auto menu = sceneInput.slot(slot);
        slots[static_cast<usize>(slot)] = {.seat = m_online->consoleSeat(slot),
                                           .keyboard = sceneInput.source(slot).keyboard,
                                           .asks = (menu.start && !menu.select) || menu.escape};
    }
    const auto opening =
        OnlinePauseGate::open(slots, sceneInput.recoveryPressed(), m_online->hintScrollSeat());
    // The game refuses outside play, loading and the shop, and while this machine shops in the
    // Tower.
    if (!opening || !m_online->pause(opening->device)) {
        return false;
    }
    ui.scrollOwner = opening->device;
    ui.scrollHolds = true;
    ui.scrollPoints = opening->mayPoint;
    // The application's own services and settings, never the online game's: what is saved is
    // this machine's settings, and the room's rules never reach them.
    if (!m_pause.openOnline(renderDevice(), services(),
                            {.seat = opening->seat,
                             .controlsPlayer = opening->device,
                             .keyboard = opening->mayPoint,
                             .canShop = m_online->canShop(),
                             .host = m_online->consoleHost(),
                             .canInvite = m_online->canInvite()},
                            &m_liveSettings, m_online->consoleWorld())) {
        releaseOnlineMenu();
        return false;
    }
    window().stopRumble();
    return true;
}
void Gauntlet::releaseOnlineMenu() {
    auto& ui = m_onlineMenu;
    if (!ui.scrollHolds) {
        return;
    }
    ui.scrollHolds = false;
    if (m_online) {
        m_online->resume(ui.scrollOwner);
    }
    if (ui.scrollOwner < 0) {
        resetPlayInput();
    } else {
        m_playInput.reset(ui.scrollOwner);
    }
}
bool Gauntlet::updateOnlineMenu(f64 deltaSeconds, const SceneInput& sceneInput) {
    auto& ui = m_onlineMenu;
    u32 heldSeats = 0;
    for (s32 slot = 0; slot < static_cast<s32>(kInputSlots) && ui.scrollHolds; ++slot) {
        const auto seat = m_online->consoleSeat(slot);
        if (seat && (ui.scrollOwner < 0 || slot == ui.scrollOwner)) {
            heldSeats |= 1U << *seat;
        }
    }
    auto outcome = PauseOutcome::Running;
    switch (OnlinePauseGate::closing(m_online->playing(), m_online->hintScrollSeat(), heldSeats)) {
    case OnlinePauseGate::Closing::Now:
        // A way out chosen as the scroll burns is still taken; the end only cuts the burn short.
        outcome = OnlinePauseGate::leaveOnEnd(m_pause.leaving());
        releaseOnlineMenu();
        m_pause.close();
        break;
    case OnlinePauseGate::Closing::Burns: m_pause.resume(); break;
    case OnlinePauseGate::Closing::Stays: break;
    }
    if (m_pause.isOpen()) {
        m_pause.setShopAvailable(m_online->canShop());
        m_pause.setInvitationAvailable(m_online->canInvite());
        m_pause.followLevel(m_online->consoleWorld());
        outcome =
            m_pause.update(deltaSeconds, sceneInput.onlinePause(ui.scrollOwner, ui.scrollPoints));
        // The controls come back as the scroll starts burning away, not 42 ticks later; the
        // game keeps them still until every button on them is up.
        if (m_pause.leaving() == PauseOutcome::Resume) {
            releaseOnlineMenu();
        }
    }
    switch (outcome) {
    case PauseOutcome::CopyInvitation:
        if (const auto invitation = m_online->invitation(); !invitation.empty()) {
            window().setClipboardText(invitation);
            m_online->notify(std::string(m_strings.get("netplay.invitationCopied")));
        }
        return false;
    case PauseOutcome::Shop:
        if (m_online->openShop()) {
            ui.scrollHolds = false;
            ui.shopDevices = m_online->shopDevices();
            m_pause.close();
        }
        return false;
    case PauseOutcome::Resume: m_pause.close(); return false;
    case PauseOutcome::Title:
        m_pause.close();
        if (m_netplay) {
            leaveNetplay();
        } else {
            requestQuit();
        }
        return true;
    case PauseOutcome::Desktop:
        m_pause.close();
        requestQuit();
        return true;
    default: return false;
    }
}
bool Gauntlet::stepOnlineGame(f64 deltaSeconds, const SceneInput& sceneInput, bool menuAllowed,
                              bool blanked, const MenuInput& roomMenu) {
    auto& hold = m_onlineMenu;
    const bool opened = menuAllowed && !m_pause.isOpen() && openOnlineMenu(sceneInput);
    if (blanked) {
        resetConsoleFlights();
    }
    auto frame = blanked ? SessionInputs::Frame{} : readPlayInputs(deltaSeconds, sceneInput);
    if (m_pause.isOpen() && m_pause.leaving() == PauseOutcome::Running && hold.scrollPoints) {
        OnlinePauseGate::keepPointer(frame, hold.scrollOwner);
    }
    if (m_online->playing()) {
        TowerShopVisits::Inputs shopMenus{};
        for (const TowerShopLane& lane : m_online->shopLanes()) {
            shopMenus.at(lane.seat) = blanked ? MenuInput{} : sceneInput.slot(lane.device);
        }
        m_online->updateShops(deltaSeconds, shopMenus);
    }
    m_online->update(frame, roomMenu, !blanked);
    updateOnlineSoundtrack();
    const u32 shopReleased = hold.shopDevices & ~m_online->shopDevices();
    for (usize device = 0; device < kInputSlots; ++device) {
        if ((shopReleased & (1U << device)) != 0) {
            m_playInput.reset(static_cast<s32>(device));
        }
    }
    hold.shopDevices = m_online->shopDevices();
    if (!m_online->consoleAllowed()) {
        consoleSelect(std::nullopt);
        m_console.close();
        m_freeCamera.stop();
        m_online->consoleCapture(false);
        m_online->consoleView(m_hudHidden, std::nullopt);
        window().holdCursor(false);
    }
    return opened;
}
bool Gauntlet::settleOnlineMenu(f64 deltaSeconds, const SceneInput& sceneInput, bool opened) {
    if (m_pause.isOpen() && !opened && updateOnlineMenu(deltaSeconds, sceneInput)) {
        return true;
    }
    m_online->menuOver(m_pause.isOpen(), m_pause.askingToLeave() && m_online->consoleHost()
                                             ? std::string(m_strings.get("netplay.leaveClosesRoom"))
                                             : std::string{});
    if (m_online->playing() && !m_onlineMenu.scrollArt && !m_pause.isOpen()) {
        m_onlineMenu.scrollArt = true;
        m_pause.preload(renderDevice(), services());
    }
    return false;
}
void Gauntlet::updateOnlineTest(f64 deltaSeconds, const SceneInput& sceneInput) {
    const bool consoleOpen = updateOnlineConsole(deltaSeconds, m_pause.isOpen());
    const auto menu = consoleOpen ? MenuInput{} : sceneInput.shared();
    if (menu.escape && !m_online->playing()) {
        requestQuit();
        return;
    }
    const bool opened = stepOnlineGame(deltaSeconds, sceneInput, !consoleOpen, consoleOpen, menu);
    settleOnlineMenu(deltaSeconds, sceneInput, opened);
}
void Gauntlet::renderOnlineGame(RenderDevice& device, const Mat4& projection, f32 frameWidth,
                                f32 frameHeight) {
    m_pause.prepare(device);
    m_online->renderScene(device, projection, frameWidth, frameHeight, renderDeltaSeconds(),
                          presentationAlpha());
    if (m_pause.isOpen()) {
        m_pause.render(device, projection, frameWidth, frameHeight);
    }
    m_online->renderNotices(device, projection, frameWidth, frameHeight);
}
void Gauntlet::updateNetplay(f64 deltaSeconds, const SceneInput& sceneInput) {
    using Page = NetplayMenu::Page;
    using Action = NetplayMenu::Action;
    auto& ui = *m_netplay;
    const bool consoleOpen =
        updateOnlineConsole(deltaSeconds, ui.overlay || m_select.isOpen() || m_pause.isOpen());
    std::optional<NativeTreeProgress> checking;
    if (ui.waitingSince) {
        const auto check = m_nativeTree.poll();
        if (check == NativeTreeCheck::State::Failed) {
            ui.waitingSince.reset();
            ui.notice = assetCheckFailed(m_strings, m_nativeTree.error());
        } else if (check == NativeTreeCheck::State::Pending) {
            const f64 waited =
                std::chrono::duration<f64>(std::chrono::steady_clock::now() - *ui.waitingSince)
                    .count();
            if (NativeTreeCheck::noticeDue(waited)) {
                // The check's own count takes the status line, under its bar.
                ui.view.status.clear();
                checking = m_nativeTree.progress();
            } else {
                ui.view.status = m_strings.get("netplay.connecting");
            }
        } else {
            connectNetplay(); // opens the room, or starts a check dropped meanwhile again
        }
    }
    auto menu = consoleOpen ? MenuInput{} : sceneInput.shared();
    if (m_online) {
        const bool opened = stepOnlineGame(deltaSeconds, sceneInput, !consoleOpen && !ui.overlay,
                                           ui.overlay || m_select.isOpen() || consoleOpen, {});
        if (!ui.assetsForgotten && m_online->assetsRefused()) {
            // The recorded digest may vouch for files changed in place: the next room reads
            // every file again, while this one keeps the digest it opened with.
            ui.assetsForgotten = true;
            m_nativeTree.forget();
        }
        if (m_select.isOpen()) {
            if (m_online->lobby().page != Page::Finished) {
                updateSelect(deltaSeconds);
                return;
            }
            m_select.close();
            resetPlayInput();
        }
        if (settleOnlineMenu(deltaSeconds, sceneInput, opened)) {
            return;
        }
        if (!m_online->playing()) {
            const Page shown = ui.view.page;
            auto next = m_online->lobby();
            if (shown != Page::Leave || next.page == Page::Finished) {
                ui.view = std::move(next);
            }
            if (ui.view.page == Page::Finished) {
                ui.notice.clear();
                if (shown != Page::Finished) {
                    menu = {};
                }
            }
            if (shown == Page::Settings &&
                (ui.view.page == Page::Host || ui.view.page == Page::Guest)) {
                ui.previous = ui.view.page;
                ui.view.page = Page::Settings;
            }
            ui.overlay = true;
        } else if (m_online->playing() && ui.overlay && ui.view.page != Page::Leave) {
            ui.overlay = false;
            ui.notice.clear();
            ui.view.invitation.clear();
            ui.pendingInvitation.clear();
            setMaxFrameRate(m_config.timing.gameplayFrameRate);
        }
    }
    if (!ui.overlay) {
        return;
    }
    if (!ui.notice.empty()) {
        ui.view.status = ui.notice;
    }
    ui.menu.show(renderDevice(), m_strings, ui.view);
    const auto event = ui.menu.update(menu);
    const auto cycle = [&](u8 value, s32 count, s32 minimum = 0) {
        return static_cast<u8>(
            (static_cast<s32>(value) - minimum + event.direction + count) % count + minimum);
    };
    switch (event.action) {
    case Action::Host:
        ui.view.page = Page::Host;
        ui.pendingInvitation.clear();
        connectNetplay();
        break;
    case Action::Join: ui.view.page = Page::Join; break;
    case Action::LocalPlayers: ui.view.localPlayers = cycle(ui.view.localPlayers, 4, 1); break;
    case Action::Paste: {
        auto code = window().clipboardText();
        const auto first = code.find_first_not_of(" \r\n\t");
        const auto last = code.find_last_not_of(" \r\n\t");
        code = first == std::string::npos ? "" : code.substr(first, last - first + 1);
        if (code.empty() || code.size() > 2048 || std::ranges::any_of(code, [](char c) {
                return c <= 32 || static_cast<u8>(c) >= 127;
            })) {
            ui.notice = m_strings.get("netplay.badInvitation");
        } else {
            ui.view.invitation = std::move(code);
            ui.notice.clear();
        }
        break;
    }
    case Action::Clear: ui.view.invitation.clear(); break;
    case Action::Connect:
        ui.pendingInvitation = ui.view.invitation;
        ui.view.page = Page::Guest;
        connectNetplay();
        break;
    case Action::Copy:
        window().setClipboardText(ui.view.invitation);
        ui.notice = m_strings.get("netplay.invitationCopied");
        break;
    case Action::SelectCharacters:
        ui.notice.clear();
        if (startPlayerSelect(playerPressingStart(sceneInput))) {
            m_title.releaseMusic();
            m_title.close();
            resetPlayInput();
        }
        break;
    case Action::Start:
        if (m_online && m_online->start()) {
            ui.notice.clear();
        }
        break;
    case Action::GameSettings:
        ui.previous = ui.view.page;
        ui.view.page = Page::Settings;
        ui.notice.clear();
        break;
    case Action::Capacity:
    case Action::Difficulty:
    case Action::FriendlyFire:
    case Action::Camera:
    case Action::Rule: {
        auto rules = ui.view.settings;
        if (event.action == Action::Capacity) {
            rules.maxPlayers = cycle(rules.maxPlayers, 4, 1);
        }
        if (event.action == Action::Difficulty) {
            rules.difficulty = cycle(rules.difficulty, 3);
        }
        if (event.action == Action::FriendlyFire) {
            rules.friendlyFire = cycle(rules.friendlyFire, 3);
        }
        if (event.action == Action::Camera) {
            rules.camera = cycle(rules.camera, 2);
        }
        if (event.action == Action::Rule && event.rule < MechanicCatalog::kMostRoomRules) {
            rules.mechanics = static_cast<u8>(rules.mechanics ^ (1U << event.rule));
        }
        ui.notice.clear();
        if (rules.maxPlayers < ui.view.players) {
            ui.notice = m_strings.get("netplay.limitTooLow");
        } else if (m_online && m_online->settings(rules) &&
                   (event.action == Action::Camera || event.action == Action::Difficulty ||
                    event.action == Action::FriendlyFire)) {
            auto next = m_config;
            next.multiplayer.soloCamera = rules.camera == 1;
            next.multiplayer.hostDifficulty = rules.difficulty;
            next.multiplayer.hostFriendlyFire = static_cast<MultiplayerMode>(rules.friendlyFire);
            saveSettings(next);
        }
        break;
    }
    case Action::ReturnTitle: leaveNetplay(); return;
    case Action::Leave:
        if (ui.view.page == Page::Leave) {
            leaveNetplay();
            return;
        }
        ui.previous = ui.view.page;
        ui.view.page = Page::Leave;
        ui.notice = m_strings.get(ui.previous == Page::Host ? "netplay.leaveClosesRoom"
                                                            : "netplay.disconnect");
        break;
    case Action::Back:
        // NOLINTNEXTLINE(bugprone-branch-clone): each page leaves for its own reason
        if (ui.view.page == Page::Finished) {
            leaveNetplay();
            return;
        } else if (ui.view.page == Page::Leave || ui.view.page == Page::Settings) {
            ui.view.page = ui.previous;
            ui.notice.clear();
        } else if (ui.view.page == Page::Join) {
            ui.view.page = Page::Choose;
            ui.view.invitation.clear();
            ui.notice.clear();
        } else if (!m_online && (ui.view.page == Page::Host || ui.view.page == Page::Guest)) {
            // No room yet: back to the page it was asked from; the check carries on.
            const bool joining = ui.view.page == Page::Guest;
            ui.waitingSince.reset();
            ui.view.page = joining ? Page::Join : Page::Choose;
            ui.view.invitation = joining ? ui.pendingInvitation : std::string{};
            ui.view.status.clear();
            ui.notice.clear();
        } else if (ui.view.page == Page::Choose || !m_online) {
            leaveNetplay();
            return;
        } else {
            ui.previous = ui.view.page;
            ui.view.page = Page::Leave;
            ui.notice = m_strings.get(ui.previous == Page::Host ? "netplay.leaveClosesRoom"
                                                                : "netplay.disconnect");
        }
        break;
    default: break;
    }
    if (!ui.notice.empty()) {
        ui.view.status = ui.notice;
    }
    // A wait given up this frame shows no more of the check.
    ui.menu.progress(
        renderDevice(), m_strings, ui.waitingSince ? checking : std::nullopt, deltaSeconds,
        m_online && ui.view.page == Page::Guest ? m_online->joinProgress() : std::nullopt);
    ui.menu.show(renderDevice(), m_strings, ui.view);
}
} // namespace gdl::game
