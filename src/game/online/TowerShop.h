#pragma once

#include <array>
#include <span>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"

#include "game/characters/CharacterSave.h"
#include "game/context/GameServices.h"
#include "game/online/NativeRollbackDriver.h"
#include "game/online/TowerShopVisits.h"
#include "game/party/PlayInput.h"
#include "game/rollback/InputCommand.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/scenes/PlayScene.h"

namespace gdl::game {
class OnlineParty;
class OnlineSession;

/** This machine's visits to the online Tower's shop: the screen they fill, open through the
 * Tower stay, the lanes of the visit under way, the Tower's music held silent under it, and the
 * orders its trades and its end send to the room. */
class TowerShop {
public:
    struct Kept {
        bool progress = false;
        bool saveDue = false;
    };

    /** Opens the screen for a stage of Dark Legacy's tower that trades under the shop rule,
     * for the members of `localSeats`, and closes it for any other; false when it cannot open. */
    bool openFor(RenderDevice& device, const GameServices& services, const PlayScene& stage,
                 std::span<const u8> localSeats);
    bool openFor(RenderDevice&, const GameServices&&, const PlayScene&,
                 std::span<const u8>) = delete;
    void close(PlayScene* scene);
    bool isOpen() const { return m_screen.isOpen(); }
    bool visiting() const { return m_visits.visiting(); }
    u32 devices() const { return m_visits.devices(); }
    std::span<const TowerShopLane> lanes() const { return m_visits.lanes(); }
    const TowerShopVisits& visits() const { return m_visits; }
    TowerShopVisits& visits() { return m_visits; }
    const AfterLevelScene* screen() const { return isOpen() ? &m_screen : nullptr; }
    void settleLook() { m_screen.settleLook(); }
    static bool seatShops(const PlayScene& scene, u8 seat);
    bool canBegin(const PlayScene& scene, const NativeRollbackDriver& driver,
                  std::span<const u8> localSeats) const;
    bool begin(PlayScene& scene, NativeRollbackDriver& driver, u64 epoch,
               std::vector<TowerShopLane> lanes);
    /** One frame of the visit; the devices to hand back once it has ended. */
    u32 update(f64 seconds, const TowerShopVisits::Inputs& menus, bool playing, bool resyncing,
               PlayScene& scene, NativeRollbackDriver& driver, u64 epoch);
    /** Ends the visit ordering nothing; the devices it held. */
    u32 endNow(PlayScene* scene);
    void holdMusic(PlayScene& scene) const;
    static void requeue(NativeRollbackDriver& driver,
                        const std::array<std::vector<ShopOrder>, InputCommand::kSeats>& orders);
    void takeReceipts(std::span<const PlayScene::OutputLedger::Action> actions,
                      std::span<const u8> localSeats);
    /** Copies into `selection` the trades of its seats the room agreed through `through`. */
    Kept keepAgreed(u64 epoch, u64 through, OnlineParty& selection, const OnlineSession& session);
    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height);

private:
    u32 end(PlayScene& scene, NativeRollbackDriver& driver, u64 epoch);
    bool localHintReader(const PlayScene& scene) const;
    static bool departing(const PlayScene& scene, const NativeRollbackDriver& driver);
    static CharacterSave shown(const PlayScene& scene, const NativeRollbackDriver& driver,
                               u64 epoch, u8 seat);
    AfterLevelScene m_screen;
    TowerShopVisits m_visits;
    bool m_holdsMusic = false;
};

} // namespace gdl::game
