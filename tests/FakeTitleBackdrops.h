#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"

#include "game/menu/TitleBackdrop.h"

namespace gdl::test {

/** One of the calls a title backdrop takes. */
enum class FakeBackdropPart : u8 { Prepare, Scene, Draw };

/** A call a fake backdrop took, with the title's view for a scene or a draw. */
struct FakeBackdropCall {
    std::string backdrop; ///< the id of the backdrop called
    FakeBackdropPart part = FakeBackdropPart::Prepare;
    game::TitleBackdropView view{};
};

/** What fake backdrops did, kept apart from them so a test reads it after they have gone. */
struct FakeBackdropRecord {
    std::vector<FakeBackdropCall> calls; ///< every call taken, in turn
    std::vector<std::string> made;       ///< the id of each backdrop made, in turn
    std::vector<u32> letGo;              ///< for each made, its place among those let go; 0: held
    /// For each backdrop made, the device's idle waits as it went; 0 while held or unwatched.
    std::vector<u32> idleWaitsAtLetGo;
    u32 departures = 0; ///< how many backdrops have been let go

    /** How many calls backdrop `backdrop` took of `part`. */
    usize count(std::string_view backdrop, FakeBackdropPart part) const {
        return static_cast<usize>(std::ranges::count_if(calls, [&](const FakeBackdropCall& call) {
            return call.backdrop == backdrop && call.part == part;
        }));
    }
    /** The ids of the backdrops let go, in the order they went. */
    std::vector<std::string> destroyed() const {
        std::vector<std::string> ids(departures);
        for (usize index = 0; index < letGo.size(); ++index) {
            if (letGo[index] != 0) {
                ids[letGo[index] - 1] = made[index];
            }
        }
        return ids;
    }
};

/** A title backdrop that tells `record` of every call it takes. Its scene is one fill of
 * kSceneColor over the title's virtual screen, through a canvas of its own begun on the scene's
 * screen transform, which covers the frame when `covers` says so; its draw is one fill of
 * kCanvasColor on the title's canvas. The part `throwsIn` names throws once told, before it draws
 * anything. Given a device's count of idle waits, it notes the count as it goes. */
class FakeTitleBackdrop final : public game::TitleBackdrop {
public:
    static constexpr Color kSceneColor = Color::rgba(10, 20, 30);
    static constexpr Color kCanvasColor = Color::rgba(40, 50, 60);
    static constexpr Rect kScreen{0.0f, 0.0f, 512.0f, 384.0f};

    FakeTitleBackdrop(std::string id, FakeBackdropRecord& record, const u32* idleWaits = nullptr)
        : m_id(std::move(id)), m_record(record), m_made(record.made.size()),
          m_idleWaits(idleWaits) {
        m_record.made.push_back(m_id);
        m_record.letGo.push_back(0);
        m_record.idleWaitsAtLetGo.push_back(0);
    }
    // Its going allocates nothing, as a destructor must not throw.
    ~FakeTitleBackdrop() override {
        m_record.letGo[m_made] = ++m_record.departures;
        if (m_idleWaits != nullptr) {
            m_record.idleWaitsAtLetGo[m_made] = *m_idleWaits;
        }
    }
    GDL_NON_COPYABLE_NON_MOVABLE(FakeTitleBackdrop);

    std::string_view id() const override { return m_id; }
    void prepare(RenderDevice& /*device*/) override { take(FakeBackdropPart::Prepare, {}); }
    bool drawScene(const game::TitleBackdropScene& scene,
                   const game::TitleBackdropView& view) override {
        take(FakeBackdropPart::Scene, view);
        Canvas canvas;
        canvas.begin(scene.device, scene.screen);
        canvas.fill(kScreen, kSceneColor);
        canvas.end();
        return covers;
    }
    void draw(game::TitleBackdropFrame& frame, const game::TitleBackdropView& view) override {
        take(FakeBackdropPart::Draw, view);
        frame.canvas.fill(kScreen, kCanvasColor);
    }

    bool covers = false;                      ///< whether its scene covers the frame
    std::optional<FakeBackdropPart> throwsIn; ///< the call that throws

private:
    void take(FakeBackdropPart part, const game::TitleBackdropView& view) {
        m_record.calls.push_back({m_id, part, view});
        if (throwsIn == part) {
            throw std::runtime_error("the fake background broke");
        }
    }

    std::string m_id;
    FakeBackdropRecord& m_record;
    usize m_made;           ///< its place among the backdrops `m_record` saw made
    const u32* m_idleWaits; ///< the device's count of idle waits; none unwatched
};

/** The title backdrops a test's installation offers: `offered` as it stands, each ask counted.
 * Each open is kept; it makes a FakeTitleBackdrop reporting to `record`, covering as `covers`
 * says, throwing in `throwsIn` and watching `idleWaits`, unless the id is one of `failing` (no
 * backdrop) or `throwing` (the opening throws). */
class FakeTitleBackdrops final : public game::TitleBackdrops {
public:
    std::span<const game::TitleBackdropOffer> offers() override {
        ++asks;
        return offered;
    }
    std::unique_ptr<game::TitleBackdrop> open(std::string_view id,
                                              RenderDevice& /*device*/) override {
        opened.emplace_back(id);
        if (std::ranges::find(failing, id) != failing.end()) {
            return nullptr;
        }
        if (std::ranges::find(throwing, id) != throwing.end()) {
            throw std::runtime_error("the fake background would not open");
        }
        auto backdrop = std::make_unique<FakeTitleBackdrop>(std::string{id}, record, idleWaits);
        backdrop->covers = covers;
        backdrop->throwsIn = throwsIn;
        return backdrop;
    }

    std::vector<game::TitleBackdropOffer> offered; ///< usable or not, in the order offered
    std::vector<std::string> failing;              ///< the ids whose backdrops do not open
    std::vector<std::string> throwing;             ///< the ids whose openings throw
    bool covers = false;                           ///< whether the backdrops made cover the frame
    std::optional<FakeBackdropPart> throwsIn;      ///< where the backdrops made throw
    /// A device's count of idle waits, which each backdrop made notes as it goes; it must
    /// outlive them.
    const u32* idleWaits = nullptr;
    FakeBackdropRecord record;       ///< what the backdrops opened did, together
    std::vector<std::string> opened; ///< each id asked for, in turn
    u32 asks = 0;
};

} // namespace gdl::test
