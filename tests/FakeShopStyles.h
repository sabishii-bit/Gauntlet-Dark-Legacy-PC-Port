#pragma once

#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/shop/ShopLook.h"

namespace gdl::test {

/** What a test's shop looks did, kept apart from them so that it outlives each. */
struct FakeShopRecord {
    s32 draws = 0;                ///< frames a look drew
    s32 looksLetGo = 0;           ///< looks destroyed
    u32 idleWaitsAtLetGo = 0;     ///< the device's idle waits when the last was destroyed
    std::vector<s32> phasesSeen;  ///< the first lane's phase at each frame drawn
    std::vector<f64> secondsSeen; ///< the screen's clock at each frame drawn
    bool borrowed = false;        ///< whether a look found Dark Legacy's art by name
    std::vector<std::vector<game::ShopEvent>> eventsSeen; ///< the cues handed at each frame
};

/** A look that fills its marker over the screen, lays out one Continue control per lane, and
 * throws on the frame told to. */
class FakeShopLook final : public game::ShopLook {
public:
    static constexpr Color kMarker = Color::rgba(12, 200, 34, 255);
    static constexpr Rect kContinue{4, 4, 40, 10};

    FakeShopLook(std::string id, FakeShopRecord& record, const u32& idleWaits, s32 throwsOnDraw)
        : m_id(std::move(id)), m_record(record), m_idleWaits(idleWaits),
          m_throwsOnDraw(throwsOnDraw) {}
    ~FakeShopLook() override {
        ++m_record.looksLetGo;
        m_record.idleWaitsAtLetGo = m_idleWaits;
    }
    FakeShopLook(const FakeShopLook&) = delete;
    FakeShopLook& operator=(const FakeShopLook&) = delete;

    std::string_view id() const override { return m_id; }
    Rect laneArea(s32 seat) const override {
        return {static_cast<f32>(seat) * 100.0f, 0, 100, 300};
    }
    void draw(game::ShopLookFrame& frame, const game::ShopLookView& view) override {
        frame.canvas.fill(Rect{0, 0, 512, 384}, kMarker);
        m_record.borrowed = frame.darkLegacy.art("SHP_GOLD") != nullptr;
        for (const game::ShopLane& lane : view.session.lanes()) {
            const Rect area = laneArea(lane.member.player);
            frame.controls.add(
                Rect{area.x + kContinue.x, kContinue.y, kContinue.width, kContinue.height},
                {lane.member.player, lane.phase, game::ShopPointerAction::Continue, 0}, area);
        }
        if (++m_record.draws == m_throwsOnDraw) {
            throw std::runtime_error("the fake look throws");
        }
        if (!view.session.lanes().empty()) {
            m_record.phasesSeen.push_back(static_cast<s32>(view.session.lanes()[0].phase));
        }
        m_record.secondsSeen.push_back(view.seconds);
        m_record.eventsSeen.emplace_back(view.events.begin(), view.events.end());
    }

private:
    std::string m_id;
    FakeShopRecord& m_record;
    const u32& m_idleWaits;
    s32 m_throwsOnDraw;
};

/** A test's catalog of shop looks: what it offers, which ids fail to open, and what was asked. */
class FakeShopStyles final : public game::ShopStyles {
public:
    explicit FakeShopStyles(const u32& idleWaits) : m_idleWaits(idleWaits) {}
    /** Each ask builds the list afresh, as the game's catalog does: a span from an earlier ask
     * points at a list since freed. */
    std::span<const game::ShopStyleOffer> offers() override {
        ++asks;
        m_built = std::vector<game::ShopStyleOffer>(offered);
        return m_built;
    }
    std::unique_ptr<game::ShopLook> open(std::string_view id, RenderDevice& /*device*/,
                                         game::DarkLegacyShopArt& /*darkLegacy*/,
                                         std::span<const game::PartyMember> party) override {
        opened.emplace_back(id);
        partySize = party.size();
        if (failing) {
            return nullptr;
        }
        return std::make_unique<FakeShopLook>(std::string(id), record, m_idleWaits, throwsOnDraw);
    }

    std::vector<game::ShopStyleOffer> offered;
    std::vector<std::string> opened;
    FakeShopRecord record;
    usize partySize = 0;
    s32 asks = 0;
    s32 throwsOnDraw = 0; ///< the frame a look opened from now throws on; 0 for never
    bool failing = false;

private:
    const u32& m_idleWaits;
    std::vector<game::ShopStyleOffer> m_built;
};

} // namespace gdl::test
