#pragma once
#ifndef GDL_ENABLE_NETPLAY
#error GDL_ENABLE_NETPLAY must be set for OnlineRun
#endif
#include <array>
#include <chrono>
#include <future>
#include <vector>

#include "game/app/OnlineRun.h"
#if GDL_ENABLE_NETPLAY
#include "engine/net/SessionTransport.h"

#include "game/app/NativeOnlineIdentity.h"
#include "game/app/SessionNoticeObserver.h"
#include "game/netplay/HostedRoom.h"
#include "game/netplay/OnlineParty.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/tower/TowerGateways.h"
#endif
namespace gdl::game {
struct OnlineRun::Impl {
#if GDL_ENABLE_NETPLAY
    RenderDevice* device = nullptr;
    GameServices services;
    OnlineLinks links;
    std::vector<GatewayWorld> expansions;
    GameConfig config;
    LevelRef initial;
    PlayOptions options;
    std::unique_ptr<SessionTransport> transport;
    std::unique_ptr<HostedRoom> service;
    std::unique_ptr<OnlineSession> session;
    std::filesystem::path invitationOutput;
    bool invitationWritten = false;
    OnlineParty selection;
    NativeOnlinePlay nativePlay;
    std::unique_ptr<NativePlaySetup> nativeSetup;
    std::optional<NativeOnlineIdentity::Inputs> identityInputs;
    std::future<std::optional<NativeOnlineIdentity::Result>> identityResult;
    std::string build;
    std::string content;
    bool nativeConfigured = false;
    bool autoStart = false;
    bool dropIn = false;
    bool interactive = false;
    bool startRequested = false;
    bool selected = false;
    u8 localPlayers = 1;
    bool finished = false;
    u64 reportedEpoch = 0;
    u64 reportedTick = 0;
    std::optional<std::chrono::steady_clock::time_point> linksDue;
    PeerSet linksQuiet;
    PeerSet linksDropped;
    SessionNoticeObserver notices;
    std::string menuLine;
    std::optional<StartupDelay> chosenDelay;
    void finish();
    void chooseStartupDelay();
#endif
};
}
