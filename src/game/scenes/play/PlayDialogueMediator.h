#pragma once
#include <optional>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/hud/LevelMessages.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayHistoryProxy.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/tower/GatewayDeparture.h"
#include "game/tower/SumnerFigure.h"
#include "game/tower/SumnerVisit.h"

namespace gdl::game {
class PlayDialogueMediator {
public:
    void connectLevel(LevelWorld* world, RenderDevice* device) {
        m_world = world;
        m_device = device;
    }
    PlayDialogueMediator(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                         PlayPartyFacade& partyRef)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef) {}

    void presentCanvas(const Mat4& projection) { m_presentedCanvas = projection; }
    void clearCanvas() { m_presentedCanvas.reset(); }
    void bindGateways(TowerGateways* gateways) { m_gateways = gateways; }
    const TowerGateways* gateways() const { return m_gateways; }
    void updateSumnerVisit(f32 seconds);
    void updateHints(const SessionInputs::Frame& inputs, s32 ticks);
    PlayInput captureNativeInput(s32 player, PlayInput input) const;
    void advanceScroll(s32 ticks, const SessionInputs::Frame& inputs);
    void filterDismissal(SessionInputs::Frame& inputs);
    bool openMessage(std::string_view name, usize page);
    bool hintScrollShown() const;
    s32 liveHintReader() const;
    void openImportedDialogue();

    bool messageActive() const { return m_messages.active(); }
    bool visiting() const { return m_sumnerVisit.active(); }
    const TextPainter& text() const { return m_messages.text(); }
    const MessageTable& strings() const { return m_messages.strings(); }
    const SumnerFigure& sumner() const { return m_sumner; }
    const auto& scroll() const { return m_messages.scroll(); }
    decltype(auto) look() const { return m_messages.look(); }
    const auto& hintMenu() const { return m_sumnerVisit.menu(); }
    s32 hintOwner() const { return visiting() ? m_sumnerVisit.owner() : -1; }
    const GatewayDeparture& gateway() const { return m_gatewayDeparture; }
    void beginGateway(GatewayDestination destination) { m_gatewayDeparture.begin(destination); }
    void cancelGateway() { m_gatewayDeparture.cancel(); }
    GatewayDeparture::Step stepGateway(s32 ticks) { return m_gatewayDeparture.update(ticks); }
    void clearVisit() {
        m_sumnerVisit.clear();
        clearGateways();
    }
    void clearMessages() { m_messages.clear(); }
    void clearFigure() { m_sumner.clear(); }
    void releaseReader(s32 seat);
    void capture() { m_sumner.capturePresentation(); }
    void animate(f32 seconds) { m_sumner.update(seconds); }
    void drawMessages(Canvas& canvas) const { m_messages.draw(canvas); }
    void drawHints(Canvas& canvas) { m_sumnerVisit.draw(canvas, m_messages.text()); }
    void drawFigure(RenderDevice& device, const Mat4& clip, f32 blend) {
        m_sumner.draw(device, clip, m_world->lighting(), blend);
    }
    void openPages(std::span<const std::string> pages, ScrollStyle style = {}) {
        m_messages.openImported(*m_device, pages, m_level.services().strings, style);
    }
    void arrive();
    void loadMessages(RenderDevice& device, TextureSet& textures);
    void loadGuide(RenderDevice& device, TextureSet& textures, LevelWorld& world);
    bool prepare(RenderDevice& device);
    bool nativeReady() const {
        return m_messages.nativeReady() &&
               (!m_world->usesTowerScripts() || m_sumnerVisit.nativeReady(m_messages.text()));
    }

    auto sumnerHistory() { return PlayHistoryProxy{m_sumner}; }

    auto messagesHistory() { return PlayHistoryProxy{m_messages}; }

    auto sumnerVisitHistory() { return PlayHistoryProxy{m_sumnerVisit}; }

    const TowerWelcome& welcome() const { return m_welcome; }
    void beginWelcome(const PlayOptions& options, std::span<const PartyMember> party);
    void clearWelcome() {
        m_welcome.clear();
        m_levelBeaten.reset();
    }
    bool holdWelcome(s32 ticks) { return m_welcome.hold(ticks); }
    const auto& levelBeaten() const { return m_levelBeaten; }
    void setLiveHints(bool live) { m_liveHints = live; }

    void saveControl(PlayControlState& out) const;
    void restoreControl(const PlayControlState& in);

private:
    void clearGateways() {
        m_gatewayHere = {};
        m_gatewayChoices.clear();
        m_gatewayDeparture.cancel();
    }
    void arrivalScrollOpened(TowerWelcome::Due opened);
    LevelWorld* m_world = nullptr;
    RenderDevice* m_device = nullptr;
    std::optional<LevelBeaten> m_levelBeaten;
    TowerWelcome m_welcome;
    bool m_liveHints = false;

    SumnerFigure m_sumner;
    LevelMessages m_messages;
    SumnerVisit m_sumnerVisit;
    GatewayDeparture m_gatewayDeparture;

    LevelSoundscape& m_audio;
    TowerGateways* m_gateways = nullptr;
    std::optional<Mat4> m_presentedCanvas;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    GatewayDestination m_gatewayHere;
    std::vector<GatewayChoice> m_gatewayChoices;
    u32 acceptedPlayers(const SessionInputs::Frame& inputs) const;
    bool offersGateways() const;
    void openGatewayChoices();
    bool takeGatewayChoice(s32 code);
    MenuInput menuInput(MenuInput input) const;
    void updateImportedDialogue(const SessionInputs::Frame& inputs, s32 ticks);
};
}
