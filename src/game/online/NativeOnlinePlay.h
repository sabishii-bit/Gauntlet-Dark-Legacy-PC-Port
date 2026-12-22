#pragma once

#include <memory>
#include <span>
#include <string_view>

#include "engine/core/Types.h"

#include "game/online/NativePlaySetup.h"
#include "game/online/NativeRollbackDriver.h"
#include "game/online/OnlineCompletion.h"
#include "game/online/OnlineLevelEntry.h"
#include "game/online/OnlineLinks.h"
#include "game/online/SecretReturnCommand.h"
#include "game/online/StageOpeningBuilder.h"
#include "game/online/TowerShopVisits.h"
#include "game/rollback/InputJournal.h"

namespace gdl::game {
class AfterLevelScene;
class OnlineParty;
class OnlineSession;

class NativeOnlinePlay {
public:
    enum class Phase : u8 {
        Closed,
        Loading,
        Playing,
        Paused,
        Shopping,
        Resyncing,
        Finished,
        Failed
    };
    enum class Failure : u8 { None, Session, Scene, Assets, Input, Presentation, Party };
    static constexpr usize kHeardShopSteps = 6;
    static bool shopCuesHeard(bool host, usize held) { return host || held < kHeardShopSteps; }

    NativeOnlinePlay();
    ~NativeOnlinePlay();
    NativeOnlinePlay(const NativeOnlinePlay&) = delete;
    NativeOnlinePlay& operator=(const NativeOnlinePlay&) = delete;
    NativeOnlinePlay(NativeOnlinePlay&&) = delete;
    NativeOnlinePlay& operator=(NativeOnlinePlay&&) = delete;

    using Links = OnlineLinks;
    bool follow(RenderDevice& device, const GameServices& services, OnlineSession& session,
                const GameConfig& config, const Links& links);

    bool open(RenderDevice& device, const GameServices& services, OnlineSession& session,
              OnlineParty& selection, std::unique_ptr<NativePlaySetup> setup, const Links& links);
    void close();
    Phase update(const SessionInputs::Frame& devices, bool read = true);
    bool pause(s32 device = -1);
    bool resume(s32 device = -1);
    u32 pausedDevices() const;
    u32 releasingDevices() const;
    void setMenuOver(bool over);
    s32 hintScrollOwner() const;
    bool hintScrollShown() const;
    void followSettings(const GameConfig& local);
    const GameConfig& presentedConfig() const;
    const NativePlaySetup* setup() const;
    bool canShop() const;
    bool openShop();
    std::span<const TowerShopLane> shopLanes() const;
    void updateShops(f64 seconds, const TowerShopVisits::Inputs& menus);
    u32 shopDevices() const;
    void endShopVisit();
    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height, f64 seconds,
                f32 frameBlend);

    Phase phase() const;
    Failure failure() const;
    std::string_view failureDetail() const;
    NativeRollbackDriver::Status outcome() const;
    const PlayScene* scene() const;
    const LevelWorld* world() const;
    const StageOpeningBuilder::Opening* stageOpening() const;
    const SecretReturnCommand* stageReturn() const;
    const EpochInputJournal* stageJournal() const;
    std::optional<NativeStateDigest::Digest>
    stageDigest(PlayScene::NativeDigestProfile* profile = nullptr);
    void consoleCapture(bool captured);
    void consoleView(bool hideHud, const std::optional<WorldCamera>& camera);
    void consoleSelect(const std::optional<SceneSelection>& selection);
    std::optional<SceneSelection> consolePick(Vec2 cursor);
    std::vector<std::string> takeConsoleReplies();
    u64 simulatedTick() const;
    u64 confirmedTick() const;
    std::optional<u64> repairThrough() const;
    NativeRollbackDriver::Statistics rollbackStatistics() const;
    OnlineLevelEntry::Phase entryPhase() const;
    bool entryVisible() const;
    const OnlineCompletion& completion() const;
    const AfterLevelScene* shopScene() const;
    const AfterLevelScene* towerShopScene() const;

    static std::optional<u32> sceneId(const LevelCatalog& catalog, const LevelRef& level);
    static std::optional<LevelRef> levelOf(const LevelCatalog& catalog, u32 scene);

private:
    struct Data;
    std::unique_ptr<Data> m_data;
};
}
