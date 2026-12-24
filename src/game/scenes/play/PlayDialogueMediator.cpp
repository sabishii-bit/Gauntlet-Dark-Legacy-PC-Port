#include "game/scenes/play/PlayDialogueMediator.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "game/tower/TowerGateways.h"
#include "game/widgets/DialoguePresentation.h"

namespace gdl::game {
namespace {
constexpr std::string_view kMenuMoveSound = "S_OPTMENUMOVVRT";
constexpr std::string_view kMenuSelectSound = "S_OPTMENUSEL";
constexpr std::string_view kMenuExitSound = "S_OPTMENUEXIT";
constexpr std::string_view kScrollBurnSound = "S_OPTMENUSCROLL";
}

void PlayDialogueMediator::updateSumnerVisit(f32 seconds) {
    const std::optional<s32> player =
        TowerWelcome::visitorOf(m_world->triggers(), m_party.members());
    if (m_sumnerVisit.visit(seconds, player, m_sumner.loaded(), m_messages.text(),
                            m_level.services().config, m_level.services().strings,
                            offersGateways())) {
        m_sumner.play(SumnerFigure::kWelcomeIndex);
    }
}

void PlayDialogueMediator::updateHints(const SessionInputs::Frame& inputs, s32 ticks) {
    if (m_world->imported()) {
        updateImportedDialogue(inputs, ticks);
        return;
    }
    const auto player = static_cast<usize>(std::max(m_sumnerVisit.owner(), 0));
    PlayInput input = player < inputs.size() ? inputs[player] : PlayInput{};
    input.menu = menuInput(std::move(input.menu));

    const bool heard = hintScrollShown();
    const auto sound = [this, heard](std::string_view name) {
        if (heard) {
            m_audio.playNamed(name);
        }
    };
    const HintMenuEvent event =
        m_sumnerVisit.updateNative(*m_device, static_cast<s32>(player), input.menu, ticks,
                                   input.hintTopic, input.hintRevision);
    switch (event.kind) {
    case HintMenuEvent::Kind::Moved: sound(kMenuMoveSound); break;
    case HintMenuEvent::Kind::Asked: {
        sound(kMenuSelectSound);
        if (event.topic == kGatewayTopic) {
            openGatewayChoices();
            break;
        }
        std::vector<ClassProgress> party;
        party.reserve(m_party.size());
        for (const PlayerRuntime& runtime : m_party.members()) {
            if (!runtime.departed) {
                party.push_back(runtime.actor.save().progress());
            }
        }
        m_sumnerVisit.answer(event.topic, m_messages.text(), m_level.services().strings,
                             HintKnowledge::ofParty(party));
        break;
    }
    case HintMenuEvent::Kind::Returned: sound(kMenuExitSound); break;
    case HintMenuEvent::Kind::Left:
        sound(m_sumnerVisit.menu().burning() ? kScrollBurnSound : kMenuExitSound);
        m_sumner.play(SumnerFigure::kGoAwayIndex);
        break;
    case HintMenuEvent::Kind::Chose:
        sound(kMenuSelectSound);
        if (m_sumnerVisit.menu().burning()) {
            sound(kScrollBurnSound);
        }

        if (takeGatewayChoice(event.topic)) {
            m_sumner.play(SumnerFigure::kGestureIndex);
        }
        break;
    case HintMenuEvent::Kind::None: break;
    }
}

PlayInput PlayDialogueMediator::captureNativeInput(s32 player, PlayInput input) const {
    input.hintTopic = 0;
    input.hintRevision = 0;
    if (!m_level.isOpen() || player < 0 || player != m_sumnerVisit.owner() ||
        !m_sumnerVisit.active()) {
        return input;
    }
    MenuInput pointer = input.menu;
    if (pointer.pointerNormalized) {
        if (!m_presentedCanvas) {
            return input;
        }
        pointer = mapMenuPointer(std::move(pointer), *m_presentedCanvas);
    }
    input.menu.back |= pointer.pointerBack;
    input.hintTopic = m_sumnerVisit.captureTopic(player, pointer);
    if (input.hintTopic != 0) {
        input.hintRevision = m_sumnerVisit.menu().revision();
    }
    return input;
}

u32 PlayDialogueMediator::acceptedPlayers(const SessionInputs::Frame& inputs) const {
    u32 accepted = 0;
    for (const PlayerRuntime& runtime : m_party.members()) {
        const PlayerActor& actor = runtime.actor;
        const auto player = static_cast<usize>(actor.player());
        if (!runtime.departed && player < inputs.size() &&
            (inputs[player].menu.buttonPressed || inputs[player].menu.select ||
             inputs[player].menu.back || inputs[player].menu.start ||
             inputs[player].menu.pointerPressed || inputs[player].menu.pointerBack)) {
            accepted |= 1U << player;
        }
    }
    return accepted;
}

void PlayDialogueMediator::filterDismissal(SessionInputs::Frame& inputs) {
    for (usize i = 0; i < inputs.size(); ++i) {
        auto& input = inputs[i];
        if (m_messages.suppressButtons(1U << i, buttonsUp(input))) {
            PlayInput walking;
            walking.move = input.move;
            walking.freeMove = input.freeMove;
            walking.aimDirection = input.aimDirection;
            input = walking;
        }
    }
}

void PlayDialogueMediator::advanceScroll(s32 ticks, const SessionInputs::Frame& inputs) {
    const LevelMessages::Cues cues = m_messages.step(ticks, acceptedPlayers(inputs));
    if (cues.stopVoice) {
        m_audio.stopVoice();
    }
    if (cues.burnSound) {
        m_audio.playNamed(kScrollBurnSound);
    }
    if (!m_messages.active()) {
        arrivalScrollOpened(m_welcome.scrollClosed(
            *m_device, m_messages, m_level.services().strings, m_world->layout(), m_sumner));
    }
}

bool PlayDialogueMediator::openMessage(std::string_view name, usize page) {
    return m_device != nullptr && liveHintReader() < 0 &&
           m_messages.open(*m_device, name, m_level.services().strings, page);
}

bool PlayDialogueMediator::hintScrollShown() const {
    if (!m_sumnerVisit.active()) {
        return false;
    }

    const s32 owner = m_sumnerVisit.owner();
    return owner < 0 || owner >= PlayLevelContext::kPlayerCount ||
           ((static_cast<u32>(m_party.localSeats()) >> static_cast<u32>(owner)) & 1U) != 0;
}

s32 PlayDialogueMediator::liveHintReader() const {
    const s32 owner = m_sumnerVisit.owner();
    const bool live = m_liveHints && m_sumnerVisit.active() && m_world != nullptr &&
                      m_world->imported() == nullptr && owner >= 0 &&
                      owner < PlayLevelContext::kPlayerCount;
    return live ? owner : -1;
}

void PlayDialogueMediator::arrivalScrollOpened(TowerWelcome::Due opened) {
    if (opened == TowerWelcome::Due::Gateways) {
        m_party.tellGateways();
    }
}

bool PlayDialogueMediator::offersGateways() const {
    return m_gateways != nullptr &&
           std::ranges::any_of(m_party.members(), [](const PlayerRuntime& runtime) {
               return !runtime.departed && gatewaysUnlocked(runtime.actor.save());
           });
}

void PlayDialogueMediator::openGatewayChoices() {
    if (m_gateways == nullptr || m_level.services().strings == nullptr) {
        return;
    }

    m_gatewayChoices = gatewayChoices(m_gateways->worlds(), m_gatewayHere);
    std::vector<MenuItem> rows;
    rows.reserve(m_gatewayChoices.size());
    for (usize i = 0; i < m_gatewayChoices.size(); ++i) {
        const GatewayChoice& choice = m_gatewayChoices[i];
        MenuItem row{std::string(m_level.services().strings->get(choice.label)),
                     static_cast<s32>(i)};
        row.enabled = choice.enabled;
        rows.push_back(std::move(row));
    }
    m_sumnerVisit.choose(std::move(rows));
}

bool PlayDialogueMediator::takeGatewayChoice(s32 code) {
    if (code < 0 || static_cast<usize>(code) >= m_gatewayChoices.size()) {
        return false;
    }
    const GatewayChoice& choice = m_gatewayChoices[static_cast<usize>(code)];
    if (!choice.enabled) {
        return false;
    }
    m_gatewayDeparture.begin(choice.destination);
    return true;
}

void PlayDialogueMediator::releaseReader(s32 seat) {
    if (seat < 0 || m_sumnerVisit.owner() != seat) {
        return;
    }
    m_sumnerVisit.release(seat);
    if (m_world && m_world->imported()) {
        m_world->imported()->dismissDialogue();
    }
}

void PlayDialogueMediator::openImportedDialogue() {
    auto* imported = m_world->imported();
    if (!imported || m_messages.active() || m_sumnerVisit.active()) {
        return;
    }
    const auto request = imported->takeDialogue();
    if (!request) {
        return;
    }
    if (!m_level.services().strings || !m_level.services().config) {
        imported->dismissDialogue();
        return;
    }
    const auto& strings = *m_level.services().strings;
    HintMenuLabels labels;
    if (!request->title.empty()) {
        labels.title = strings.get(request->title);
    }
    labels.player = strings.get("menu.player");
    if (const auto slot = labels.player.find("{}"); slot != std::string::npos) {
        labels.player.replace(slot, 2, std::to_string(request->player + 1));
    }
    for (const auto& topic : request->topics) {
        labels.topics.push_back({std::string{strings.get(topic.label)}, topic.code});
    }

    m_gatewayHere = {};
    if (request->gateways && m_gateways != nullptr) {
        const usize row = std::min(request->gateways->row, labels.topics.size());
        labels.topics.insert(labels.topics.begin() + static_cast<std::ptrdiff_t>(row),
                             MenuItem{std::string{strings.get(kGatewayTopicText)}, kGatewayTopic});
        m_gatewayHere = GatewayDestination{request->gateways->world};
    }
    const auto& config = *m_level.services().config;
    MenuScreen screen;
    screen.width = static_cast<s32>(config.display.virtualWidth);
    screen.height = static_cast<s32>(config.display.virtualHeight);
    screen.horizontalFov = config.horizontalFovRadians();
    const auto* style = imported->messagePresentation();
    const auto* art = style ? style->menuTextures() : nullptr;
    const auto& text = art ? style->text() : m_messages.text();
    auto definition = art ? style->nativeTopics(labels.title, labels.topics) : std::nullopt;
    if (!m_sumnerVisit.openTopics(request->player, text, screen, std::move(labels),
                                  std::move(definition))) {
        imported->dismissDialogue();
    }
}

MenuInput PlayDialogueMediator::menuInput(MenuInput input) const {
    if (input.pointerNormalized) {
        if (m_presentedCanvas) {
            input = mapMenuPointer(std::move(input), *m_presentedCanvas);
        } else {
            input.pointer.reset();
        }
    }
    input.back |= input.pointerBack;
    return input;
}

void PlayDialogueMediator::updateImportedDialogue(const SessionInputs::Frame& inputs, s32 ticks) {
    auto* imported = m_world->imported();
    if (!imported) {
        return;
    }
    const auto owner = m_sumnerVisit.owner();
    MenuInput input = owner >= 0 && static_cast<usize>(owner) < inputs.size()
                          ? inputs[static_cast<usize>(owner)].menu
                          : MenuInput{};

    input = menuInput(std::move(input));
    input.back |= input.escape;
    const auto* command = owner >= 0 && static_cast<usize>(owner) < inputs.size()
                              ? &inputs[static_cast<usize>(owner)]
                              : nullptr;
    const auto event =
        m_sumnerVisit.updateNative(*m_device, owner, input, ticks, command ? command->hintTopic : 0,
                                   command ? command->hintRevision : 0);
    if (event.kind == HintMenuEvent::Kind::Asked && event.topic == kGatewayTopic &&
        m_gateways != nullptr) {
        openGatewayChoices();
    } else if (event.kind == HintMenuEvent::Kind::Chose) {
        takeGatewayChoice(event.topic);
        m_sumnerVisit.closeTopics();
        imported->dismissDialogue();
    } else if (event.kind == HintMenuEvent::Kind::Asked) {
        const auto keys = imported->answerDialogue(event.topic);
        m_sumnerVisit.closeTopics();
        if (m_level.services().strings) {
            std::vector<std::string> pages;
            pages.reserve(keys.size());
            for (const auto& key : keys) {
                pages.emplace_back(m_level.services().strings->get(key));
            }
            if (!pages.empty()) {
                m_messages.openImported(*m_device, pages, m_level.services().strings);
            }
        }
        imported->dismissDialogue();
    } else if (event.kind == HintMenuEvent::Kind::Left) {
        imported->dismissDialogue();
    }
    if (command && !m_sumnerVisit.active() && !buttonsUp(*command)) {
        m_messages.waitForRelease(1U << static_cast<u32>(owner));
    }
}

void PlayDialogueMediator::loadMessages(RenderDevice& device, TextureSet& textures) {
    auto& world = *m_world;
    const auto& services = m_level.services();
    m_messages.load(device, textures, m_level.services().unpackedRoot, m_level.services().strings);
    if (auto* imported = world.imported()) {
        imported->bindStrings(services.strings);
        m_messages.setPresentation(imported->messagePresentation());
    }
}

void PlayDialogueMediator::loadGuide(RenderDevice& device, TextureSet& textures,
                                     LevelWorld& world) {
    if (world.usesTowerScripts() || world.imported()) {
        m_sumnerVisit.load(device, textures, m_world->powerups(), m_level.services().unpackedRoot,
                           m_level.services().strings);
    }
    if (const auto* imported = world.imported()) {
        const auto* style = imported->messagePresentation();
        if (const auto* art = style ? style->menuTextures() : nullptr) {
            m_sumnerVisit.bindTopicArt(*art, *style);
        }
    }
    if (world.usesTowerScripts()) {
        m_sumner.load(device, world.items(), world.layout());
    }
}

bool PlayDialogueMediator::prepare(RenderDevice& device) {
    m_messages.prepare(device);
    const bool hintsShown = hintScrollShown();
    if (hintsShown) {
        m_sumnerVisit.prepare(device);
    }
    return hintsShown;
}

void PlayDialogueMediator::arrive() {
    arrivalScrollOpened(m_welcome.arrived(*m_device, m_messages, m_level.services().strings,
                                          m_world->layout(), m_sumner));
}
void PlayDialogueMediator::beginWelcome(const PlayOptions& options,
                                        std::span<const PartyMember> party) {
    auto& world = *m_world;
    m_levelBeaten = world.usesTowerScripts() ? options.beaten : std::nullopt;
    m_welcome.open(
        world, world.usesTowerScripts() && options.welcome.value_or(TowerWelcome::freshParty(party)),
        m_levelBeaten,
        world.usesTowerScripts() && options.gatewayScroll && TowerWelcome::owesGateways(party, m_gateways));
}
void PlayDialogueMediator::saveControl(PlayControlState& out) const {
    out.welcome = m_welcome;
    out.gateway = m_gatewayDeparture;
    out.liveHints = m_liveHints;
}
void PlayDialogueMediator::restoreControl(const PlayControlState& in) {
    m_welcome = in.welcome;
    m_gatewayDeparture = in.gateway;
    m_liveHints = in.liveHints;
}
}
