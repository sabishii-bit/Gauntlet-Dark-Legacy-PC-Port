#include "game/scenes/PlayerSelectScene.h"

#include <algorithm>
#include <exception>
#include <format>
#include <utility>

#include "engine/audio/StreamSource.h"
#include "engine/core/Assert.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "game/audio/LevelSoundtracks.h"
#include "game/characters/Progression.h"
#include "game/config/GameConfig.h"
#include "game/players/PickupVoices.h"
#include "game/widgets/MenuFont.h"
#include "game/widgets/SceneInput.h"

namespace gdl::game {

namespace {

constexpr std::string_view kSelectDirectory = "SELECT";
constexpr std::string_view kStaticDirectory = "STATIC";
constexpr std::string_view kClassDataDirectory = "pdata";
constexpr std::string_view kFont8File = "fonts/font8x8.json";
constexpr std::string_view kInitialsFile = "fonts/initials.json";
constexpr std::string_view kCommonSounds = "audio/COMMON";
constexpr std::string_view kSelectSounds = "audio/SELECT";
constexpr std::string_view kSoundMusic = "S_SELECTMUS";
constexpr s32 kFont32SpaceWidth = 16;
constexpr s32 kFont8SpaceWidth = 8;
constexpr s32 kInitialsSpaceWidth = 12;
constexpr s32 kPanelTopHeight = 256;
constexpr s32 kPanelBottomHeight = 64;
constexpr Color kBackdrop = Color::rgba(8, 6, 12);

/** The character selection music of the soundtrack chosen for Dark Legacy when it is another's
 * that has music of its own there; not `own` otherwise. One whose opening throws is told of and
 * taken as music of its own that would not open. */
SelectionMusic ownSelectionMusic(const GameServices& services) {
    if (services.soundtracks == nullptr || services.config == nullptr) {
        return {};
    }
    const std::string_view chosen = services.config->audio.soundtrackFor(kDarkLegacySoundtrack);
    if (chosen == kDarkLegacySoundtrack) {
        return {};
    }
    try {
        return services.soundtracks->openSelection(chosen);
    } catch (const std::exception& e) {
        log::warn("Player select: the {} character selection music: {}", chosen, e.what());
        return {.own = true};
    }
}

std::string_view soundName(SelectSound sound) {
    switch (sound) {
    case SelectSound::Select: return "S_OPTMENUSEL";
    case SelectSound::ClassChange: return "S_OPTMENUCHAR";
    case SelectSound::CursorVertical: return "S_OPTMENUMOVVRT";
    case SelectSound::CursorHorizontal: return "S_OPTMENUMOVHRZ";
    case SelectSound::Buzzer: return "S_NO";
    case SelectSound::LetterAccept: return "S_CHOOSESELSFX";
    case SelectSound::Welcome: return "S_WELCOME";
    case SelectSound::WelcomeBack: return "S_WELCOMEBACK";
    }
    return {};
}

} // namespace

PlayerSelectScene::~PlayerSelectScene() {
    stopSounds();
}

std::string_view PlayerSelectScene::text(std::string_view id) const {
    return m_gameServices->strings != nullptr ? m_gameServices->strings->get(id) : id;
}

bool PlayerSelectScene::open(RenderDevice& device, const GameServices& services, s32 startingPlayer,
                             std::span<const PartyMember> party, bool manage,
                             SoundHandle continuingMusic, LevelWorld* tower) {
    close();
    m_gameServices = &services;
    m_screen = MenuScreen{};
    if (m_gameServices->config != nullptr) {
        m_screen.width = static_cast<s32>(m_gameServices->config->display.virtualWidth);
        m_screen.height = static_cast<s32>(m_gameServices->config->display.virtualHeight);
        m_screen.horizontalFov = m_gameServices->config->horizontalFovRadians();
        m_tickRate = static_cast<s32>(m_gameServices->config->timing.tickRate);
    }
    try {
        if (!loadResources(device, m_gameServices->unpackedRoot)) {
            return false;
        }
    } catch (const std::exception& e) {
        log::warn("Player select: {}", e.what());
        m_selectTextures.releaseTextures();
        m_staticTextures.releaseTextures();
        return false;
    }
    m_device = &device;
    if (!m_boxes.load(device, m_gameServices->unpackedRoot, m_gameServices->strings)) {
        log::warn("Player select: the status boxes are unavailable");
    }
    m_open = true;
    m_ticks.reset();
    m_time = 0;
    m_idleFrames = 0;
    m_entryParty.assign(party.begin(), party.end());
    loadSounds(m_gameServices->unpackedRoot);
    loadTower(device, tower);

    if (!m_classes.load(m_gameServices->unpackedRoot / kClassDataDirectory)) {
        log::warn("Player select: class stats are unavailable (run gdlunpack)");
    }
    if (m_gameServices->config != nullptr) {
        m_saves.selectCampaign(m_gameServices->campaignKey());
        const usize slots = m_gameServices->config->save.slots;
        if (!m_saves.open(m_gameServices->config->saveDirectory(), slots)) {
            log::warn("Player select: saving is unavailable");
        }
    }

    m_services = LaneServices{};
    m_services.slots = m_saves.opened() ? &m_saves : nullptr;
    m_services.classes = &m_classes;
    m_services.strings = m_gameServices->strings;
    m_services.controlLabels = m_gameServices->controlLabels;
    m_services.menuPainter = &m_large;
    m_services.smallPainter = &m_small;
    m_services.initialsPainter = &m_initials;
    m_services.largePainter = &m_large;
    m_services.screen = m_screen;
    m_services.playSound = [this](SelectSound sound, const SelectLane& lane) {
        playSound(sound, lane);
    };
    m_services.selectTexture = [this](std::string_view name) { return selectTexture(name); };
    m_services.staticTexture = [this](std::string_view name) { return staticTexture(name); };
    m_services.glowSheet = staticTexture("FONT32_GLOW");
    m_services.keyboardLane = MenuInputSource::kKeyboardPlayer;
    if (m_gameServices->config != nullptr) {
        for (usize player = 0; player < m_gameServices->config->controls.size(); ++player) {
            if (m_gameServices->config->controls[player].device == "keyboard") {
                m_services.keyboardLane = static_cast<s32>(player);
            }
        }
    }
    m_services.menuTextures.font = staticTexture("FONT32");
    m_services.menuTextures.glow = m_services.glowSheet;
    for (s32 i = 0; i < kLaneCount; ++i) {
        m_lanes[static_cast<usize>(i)].reset(i, &m_services);
    }
    for (const PartyMember& member : party) {
        if (member.player >= 0 && member.player < kLaneCount) {
            m_lanes[static_cast<usize>(member.player)].resume(member.save, member.slot);
        }
    }
    if (startingPlayer >= 0 && startingPlayer < kLaneCount) {
        m_lanes[static_cast<usize>(startingPlayer)].activate();
        if (manage) {
            m_lanes[static_cast<usize>(startingPlayer)].manage();
        }
    }
    startMusic(continuingMusic);
    return true;
}

bool PlayerSelectScene::openAfterLevel(RenderDevice& device, const GameServices& services,
                                       std::span<const PartyMember> party, LevelWorld* tower) {
    if (!open(device, services, -1, party, false, kNoSound, tower)) {
        return false;
    }
    for (const PartyMember& member : party) {
        if (!member.fallen && member.player >= 0 && member.player < kLaneCount) {
            m_lanes[static_cast<usize>(member.player)].manage();
        }
    }
    return true;
}

std::vector<PartyMember> PlayerSelectScene::party() const {
    std::vector<PartyMember> result;
    for (const SelectLane& lane : m_lanes) {
        if (!lane.active() || !lane.hasCharacter()) {
            continue;
        }
        PartyMember member{lane.index(), lane.save(), lane.slotInUse()};
        for (const PartyMember& before : m_entryParty) {
            if (lane.retainsEntryCharacter() && before.player == member.player &&
                before.save.name == member.save.name &&
                before.save.character == member.save.character) {
                member.helpHeard = before.helpHeard;
                member.fallen = before.fallen;
            }
        }
        result.push_back(std::move(member));
    }
    return result;
}

void PlayerSelectScene::close() {
    stopSounds();
    for (s32 i = 0; i < kLaneCount; ++i) {
        m_lanes[static_cast<usize>(i)].reset(i, nullptr);
    }
    m_camera.reset();
    m_entryParty.clear();
    m_tower = nullptr;
    m_boxes.release();
    m_selectTextures.releaseTextures();
    m_staticTextures.releaseTextures();
    m_large.setFont(nullptr, nullptr);
    m_small.setFont(nullptr, nullptr);
    m_initials.setFont(nullptr, nullptr);
    m_device = nullptr;
    m_open = false;
}

bool PlayerSelectScene::loadResources(RenderDevice& device,
                                      const std::filesystem::path& unpackedRoot) {
    if (!m_selectTextures.load(unpackedRoot / kSelectDirectory) ||
        !m_staticTextures.load(unpackedRoot / kStaticDirectory)) {
        log::warn("Player select: unpacked textures not found under {} (run gdlunpack)",
                  paths::utf8(unpackedRoot));
        return false;
    }
    if (!loadMenuFont(m_font32, unpackedRoot, kFont32SpaceWidth) ||
        !m_font8.load(unpackedRoot / kFont8File, kFont8SpaceWidth) ||
        !m_fontInitials.load(unpackedRoot / kInitialsFile, kInitialsSpaceWidth)) {
        return false;
    }
    m_device = &device;
    const Texture* font32 = staticTexture("FONT32");
    const Texture* font8 = staticTexture("FONT8X8");
    const Texture* initials = staticTexture("INITIALS");
    if (font32 == nullptr || font8 == nullptr || initials == nullptr) {
        log::warn("Player select: font textures are missing");
        return false;
    }
    m_large.setFont(&m_font32, font32);
    m_small.setFont(&m_font8, font8);
    m_initials.setFont(&m_fontInitials, initials);
    for (s32 i = 0; i < kLaneCount; ++i) {
        if (selectTexture(std::format("S1_PLYR{}", i + 1)) == nullptr ||
            selectTexture(std::format("S2_PLYR{}", i + 1)) == nullptr) {
            log::warn("Player select: lane panels are missing");
            return false;
        }
    }
    return true;
}

void PlayerSelectScene::loadSounds(const std::filesystem::path& unpackedRoot) {
    if (m_gameServices->sounds == nullptr) {
        return;
    }
    if (!m_commonSounds.load(unpackedRoot / kCommonSounds) ||
        !m_selectSounds.load(unpackedRoot / kSelectSounds)) {
        log::warn("Player select: unpacked sound banks not found under {}",
                  paths::utf8(unpackedRoot));
    }
    m_narratorSounds.load(unpackedRoot / "audio/VOICE1");
}

/** Looks into the shared tower without replacing a parked imported departure. */
void PlayerSelectScene::loadTower(RenderDevice& device, LevelWorld* tower) {
    m_camera.reset();
    m_tower = nullptr;
    // Native completion keeps this world alive until Done admits its destination.
    // Reloading it as a menu backdrop clears that departure; borrowing it would
    // also advance its gameplay in step(). Use the neutral backdrop instead.
    if (tower == nullptr || tower->imported() != nullptr) {
        return;
    }
    m_tower = tower;
    // The select screen looks into the tower, whatever level was last played.
    if ((!m_tower->built() || !m_tower->isTower()) &&
        !m_gameServices->loadLevel(device, *m_tower)) {
        return;
    }
    m_camera = m_tower->entranceCamera();
    if (!m_camera.has_value()) {
        log::warn("Player select: the tower has no entrance camera");
    }
}

/** The player's status box under the lane, as the in-game bar shows it. */
void PlayerSelectScene::drawStatusBox(const SelectLane& lane) {
    StatusBoxView view;
    view.active = lane.active();
    switch (lane.boxMode()) {
    case SelectLane::BoxMode::Character: view.mode = StatusBoxView::Mode::Character; break;
    case SelectLane::BoxMode::Status: view.mode = StatusBoxView::Mode::Status; break;
    default: view.mode = StatusBoxView::Mode::Plain; break;
    }
    view.classIndex = lane.boxClass();
    view.color = lane.active() ? lane.boxColor() : lane.index();
    view.name = lane.save().name;
    view.level = experienceLevel(lane.save().experience());
    view.gold = lane.save().gold;
    view.health = lane.save().health();
    m_boxes.draw(m_canvas, lane.index(), view, StatusBoxPainter::Strip::None);
}

const Texture* PlayerSelectScene::selectTexture(std::string_view name) {
    const auto index = m_selectTextures.find(name);
    if (!index.has_value() || m_device == nullptr) {
        return nullptr;
    }
    try {
        return &m_selectTextures.texture(*m_device, *index);
    } catch (const std::exception& e) {
        log::warn("Player select: texture {}: {}", name, e.what());
        return nullptr;
    }
}

const Texture* PlayerSelectScene::staticTexture(std::string_view name) {
    const auto index = m_staticTextures.find(name);
    if (!index.has_value() || m_device == nullptr) {
        return nullptr;
    }
    try {
        return &m_staticTextures.texture(*m_device, *index);
    } catch (const std::exception& e) {
        log::warn("Player select: texture {}: {}", name, e.what());
        return nullptr;
    }
}

void PlayerSelectScene::playSound(SelectSound sound, const SelectLane& lane) {
    if (m_gameServices->sounds == nullptr) {
        return;
    }
    const std::string_view name = soundName(sound);
    const bool greeting = sound == SelectSound::Welcome || sound == SelectSound::WelcomeBack;
    SoundSet* bank = greeting ? &m_selectSounds : &m_commonSounds;
    if (!bank->loaded()) {
        return;
    }
    const auto index = bank->find(name);
    if (!index.has_value()) {
        return;
    }
    try {
        std::erase_if(m_soundHandles, [this](SoundHandle handle) {
            return !m_gameServices->sounds->isPlaying(handle);
        });
        // AudioWithName puts every player's welcome and name in the same narration queue.
        const SoundHandle handle = m_gameServices->sounds->playAfter(
            greeting ? m_greeting : kNoSound, bank->sequence(*index), 1.0f, SoundCategory::Effects);
        if (handle == kNoSound) {
            return;
        }
        m_soundHandles.push_back(handle);
        if (greeting) {
            greetCharacter(handle, lane.save());
        }
    } catch (const std::exception& e) {
        log::warn("Player select: cannot play {}: {}", name, e.what());
    }
}

/** The greeting uses AudioWithName's trailing name: S_POJO1 while transformed,
 * otherwise the selected costume and class. Both follow the welcome in the same queue. */
void PlayerSelectScene::greetCharacter(SoundHandle greeting, const CharacterSave& save) {
    m_greeting = greeting;
    const bool pojo = PickupVoices::carriesPojo(save);
    const std::string line =
        pojo ? "S_POJO1"
             : std::format("S_{}{}1S", colorCode(save.color), classCode(save.character));
    SoundSet& bank = pojo ? m_narratorSounds : m_selectSounds;
    const auto index = bank.find(line);
    if (!index.has_value()) {
        return;
    }
    const auto name = m_gameServices->sounds->playAfter(greeting, bank.sequence(*index), 1.0f,
                                                        SoundCategory::Effects);
    if (name != kNoSound) {
        m_greeting = name;
        m_soundHandles.push_back(name);
    }
}

void PlayerSelectScene::stopSounds() {
    // Pending sequences borrow the banks. Cancel only this screen's audio before the
    // banks reload or die.
    if (m_gameServices->sounds != nullptr) {
        m_gameServices->sounds->stop(m_music);
        for (const auto handle : m_soundHandles) {
            m_gameServices->sounds->stop(handle);
        }
    }
    m_soundHandles.clear();
    m_music = kNoSound;
    m_greeting = kNoSound;
}

bool PlayerSelectScene::speaking() const {
    return m_gameServices->sounds != nullptr && m_gameServices->sounds->isPlaying(m_greeting);
}

void PlayerSelectScene::startMusic(SoundHandle continuing) {
    SoundPlayer* sounds = m_gameServices->sounds;
    if (sounds == nullptr) {
        return;
    }
    if (SelectionMusic own = ownSelectionMusic(*m_gameServices); own.own) {
        sounds->stop(continuing);
        if (own.track != nullptr) {
            m_music = sounds->playStream(std::move(own.track), true, 1.0f, SoundCategory::Music);
        }
        if (m_music == kNoSound) {
            playDarkLegacyMusic();
        }
        return;
    }
    if (sounds->isPlaying(continuing)) {
        m_music = continuing;
        return;
    }
    if (!startChosenMusic()) {
        playDarkLegacyMusic();
    }
}

void PlayerSelectScene::playDarkLegacyMusic() {
    if (!m_selectSounds.loaded()) {
        return;
    }
    const auto index = m_selectSounds.find(kSoundMusic);
    if (!index.has_value()) {
        return;
    }
    try {
        m_music = m_gameServices->sounds->play(m_selectSounds.sequence(*index), 1.0f,
                                               SoundCategory::Music);
    } catch (const std::exception& e) {
        log::warn("Player select: cannot play {}: {}", kSoundMusic, e.what());
    }
}

bool PlayerSelectScene::startChosenMusic() {
    LevelSoundtracks* soundtracks = m_gameServices->soundtracks;
    if (soundtracks == nullptr || m_gameServices->config == nullptr) {
        return false;
    }
    const std::string_view chosen =
        m_gameServices->config->audio.soundtrackFor(kDarkLegacySoundtrack);
    if (chosen == kDarkLegacySoundtrack) {
        return false;
    }
    // No settings open here, so nothing can switch: the chosen music alone is played.
    try {
        const auto offers = soundtracks->titleOffers();
        if (std::ranges::none_of(offers, [&](const SoundtrackOffer& offer) {
                return offer.id == chosen && offer.usable();
            })) {
            return false;
        }
        if (auto track = soundtracks->openTitle(chosen)) {
            m_music = m_gameServices->sounds->playStream(std::move(track), true, 1.0f,
                                                         SoundCategory::Music);
        }
    } catch (const std::exception& e) {
        log::warn("Player select: the {} main menu music: {}", chosen, e.what());
    }
    return m_music != kNoSound;
}

bool PlayerSelectScene::musicPlaying() const {
    return m_gameServices->sounds != nullptr && m_music != kNoSound &&
           m_gameServices->sounds->isPlaying(m_music);
}

s32 PlayerSelectScene::typist() const {
    s32 textOwner = -1;
    for (s32 index = 0; index < kLaneCount; ++index) {
        if (lane(index).typing() && (textOwner < 0 || index == m_services.keyboardLane)) {
            textOwner = index;
        }
    }
    return textOwner;
}

PlayerSelectScene::Inputs PlayerSelectScene::readInputs(const Input& input) const {
    if (m_gameServices->config != nullptr) {
        return SceneInput{input, *m_gameServices->config}.typing(typist());
    }
    const s32 textOwner = typist();
    Inputs inputs;
    for (s32 index = 0; index < kLaneCount; ++index) {
        auto source = MenuInputSource::forPlayer(index);
        if (textOwner >= 0) {
            // Text entry temporarily borrows the keyboard; gameplay assignments stay intact.
            source.keyboard = index == textOwner;
            source.text = index == textOwner;
        }
        inputs[static_cast<usize>(index)] = readMenuInput(input, MenuBindings{}, source);
    }
    return inputs;
}

SelectOutcome PlayerSelectScene::update(f64 deltaSeconds, const Inputs& inputs) {
    return step(m_ticks.take(deltaSeconds, m_tickRate), inputs);
}

void PlayerSelectScene::join(const Inputs& inputs) {
    if (!m_open) {
        return;
    }
    for (s32 i = 0; i < kLaneCount; ++i) {
        SelectLane& lane = m_lanes[static_cast<usize>(i)];
        if (!lane.active() && inputs[static_cast<usize>(i)].start) {
            lane.activate();
        }
    }
}

SelectOutcome PlayerSelectScene::step(s32 ticks, const Inputs& inputs) {
    if (!m_open) {
        return SelectOutcome::Running;
    }
    m_time += ticks;
    if (m_tower != nullptr && m_tower->built()) {
        m_tower->update(static_cast<f32>(ticks) / static_cast<f32>(m_tickRate));
    }
    join(inputs);

    // A lane whose file bar is being dragged keeps the pointer past its edge until it lets go;
    // meanwhile the other lanes see none, so it chooses none of their rows.
    s32 dragging = -1;
    for (const SelectLane& lane : m_lanes) {
        if (lane.draggingList()) {
            dragging = lane.index();
            break;
        }
    }
    bool leave = false;
    for (s32 i = 0; i < kLaneCount; ++i) {
        SelectLane::Frame frame;
        for (s32 j = 0; j < kLaneCount; ++j) {
            if (j == i) {
                continue;
            }
            const SelectLane& other = m_lanes[static_cast<usize>(j)];
            frame.othersActive = frame.othersActive || other.active();
            frame.othersSelecting = frame.othersSelecting || other.selecting();
            if (other.slotInUse().has_value()) {
                frame.slotsInUse.push_back(*other.slotInUse());
            }
            if (other.reservedSlot().has_value()) {
                frame.slotsInUse.push_back(*other.reservedSlot());
            }
        }
        SelectLane& lane = m_lanes[static_cast<usize>(i)];
        const auto entry = std::ranges::find(m_entryParty, i, &PartyMember::player);
        // Post-shop state 0xB waits for the tower; only state 3 can reopen its
        // character menu with Start (do_player_select). Keep its checkpoint inert.
        const bool fallen =
            lane.retainsEntryCharacter() && entry != m_entryParty.end() && entry->fallen;
        const auto laneArea =
            Rect{static_cast<f32>(lane.x()), 0, static_cast<f32>(SelectLane::kWidth),
                 static_cast<f32>(m_screen.height)};
        const MenuInput& own = inputs[static_cast<usize>(i)];
        const auto input = dragging == i ? mapMenuPointer(own, m_pointerTransform)
                                         : mapMenuPointer(own, m_pointerTransform,
                                                          dragging < 0 ? laneArea : Rect{});
        const bool wasTyping = lane.typing();
        const SelectLane::Result result = lane.update(fallen ? MenuInput{} : input, ticks, frame);
        if (lane.typing() && (!wasTyping || input.pointerPressed)) {
            m_services.keyboardLane = i;
        }
        if (result == SelectLane::Result::Leave) {
            leave = true;
        }
    }

    bool anyPlayable = false;
    bool busy = false;
    for (const SelectLane& lane : m_lanes) {
        const auto entry = std::ranges::find(m_entryParty, lane.index(), &PartyMember::player);
        const bool fallen =
            lane.retainsEntryCharacter() && entry != m_entryParty.end() && entry->fallen;
        // Fallen checkpoints stay available for saving, but cannot drive this
        // menu. They alone must not keep a departed party in a retry loop.
        anyPlayable = anyPlayable || (lane.active() && !fallen);
        busy = busy || lane.selecting() || lane.animating();
    }
    if (leave || !anyPlayable) {
        return SelectOutcome::Cancelled;
    }
    // BGMusicStart drains the narration queue before switching to the level's bank.
    m_idleFrames = busy || speaking() ? 0 : m_idleFrames + 1;
    return m_idleFrames > kIdleFrames ? SelectOutcome::Done : SelectOutcome::Running;
}

void PlayerSelectScene::render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth,
                               f32 frameHeight) {
    if (!m_open) {
        return;
    }
    const auto width = static_cast<f32>(m_screen.width);
    const auto height = static_cast<f32>(m_screen.height);
    if (towerVisible()) {
        GDL_VERIFY(m_camera.has_value(), "A visible tower requires its camera");
        const WorldCamera& camera = *m_camera;
        m_tower->draw(
            device,
            camera.clipTransform(m_screen.horizontalFov, frameWidth, frameHeight, frameProjection),
            camera);
    }
    m_pointerTransform =
        makeVirtualScreenTransform(frameProjection, width, height, frameWidth, frameHeight);
    m_canvas.begin(device, m_pointerTransform);
    if (!towerVisible()) {
        m_canvas.fillScreen(kBackdrop);
    }

    const auto laneWidth = static_cast<f32>(SelectLane::kWidth);
    for (const SelectLane& lane : m_lanes) {
        drawStatusBox(lane);
    }
    for (s32 i = 0; i < kLaneCount; ++i) {
        const SelectLane& lane = m_lanes[static_cast<usize>(i)];
        const auto left = static_cast<f32>(lane.x());
        if (const Texture* top = selectTexture(std::format("S1_PLYR{}", i + 1))) {
            m_canvas.draw(*top, Rect{left, 0.0f, laneWidth, static_cast<f32>(kPanelTopHeight)});
        }
        if (const Texture* bottom = selectTexture(std::format("S2_PLYR{}", i + 1))) {
            m_canvas.draw(*bottom, Rect{left, static_cast<f32>(kPanelTopHeight), laneWidth,
                                        static_cast<f32>(kPanelBottomHeight)});
        }
        lane.drawImages(m_canvas);
        if (const Texture* border = selectTexture("S1_BORDER")) {
            m_canvas.draw(*border, Rect{left, 0.0f, laneWidth, static_cast<f32>(kPanelTopHeight)});
        }
        if (const Texture* border = selectTexture("S2_BORDER")) {
            m_canvas.draw(*border, Rect{left, static_cast<f32>(kPanelTopHeight), laneWidth,
                                        static_cast<f32>(kPanelBottomHeight)});
        }
    }
    for (const SelectLane& lane : m_lanes) {
        lane.drawText(m_canvas, m_time);
    }
    m_canvas.maskOutside({0, 0, width, height});
    m_canvas.end();
}

} // namespace gdl::game
