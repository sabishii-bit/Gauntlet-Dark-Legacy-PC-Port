#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/ui/Canvas.h"

#include "FakeRenderDevice.h"
#include "FakeTitleBackdrops.h"
#include "LogCapture.h"
#include "game/config/GameConfig.h"
#include "game/menu/TitleBackdrop.h"
#include "game/menu/TitleBackdropSlot.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::FakeBackdropPart;

/** A catalog offering the backdrops `fake` and `other`, and `gone`, whose files have gone so
 * that it does not open; Dark Legacy's own, a fake under its id; the scene, frame and view they
 * are drawn with. */
struct SlotFixture {
    test::FakeRenderDevice device;
    test::FakeTitleBackdrops backdrops;
    test::FakeBackdropRecord darkLegacyRecord;
    test::FakeTitleBackdrop darkLegacy{std::string{kDarkLegacyTitleBackdrop}, darkLegacyRecord};
    Canvas canvas;
    const Mat4 identity{1};
    const TitleBackdropScene scene{.device = device,
                                   .frameProjection = identity,
                                   .frameWidth = 640.0f,
                                   .frameHeight = 448.0f,
                                   .screen = identity};
    TitleBackdropFrame frame{.canvas = canvas, .device = device};
    const TitleBackdropView view{.time = 12, .logoOpacity = 40};

    SlotFixture() {
        backdrops.offered = {{.id = "fake", .label = "hud.style.fake", .usable = true},
                             {.id = "other", .label = "hud.style.other", .usable = true},
                             {.id = "gone", .label = "hud.style.gone", .usable = false}};
        backdrops.failing = {"gone"};
        backdrops.idleWaits = &device.idleWaits;
    }

    void open(TitleBackdropSlot& slot, std::string_view id) { slot.open(&backdrops, id, device); }
    void settle(TitleBackdropSlot& slot, std::string_view id) { slot.settle(id, device); }
    /** Runs the call `part` of the slot's backdrop, as the title does in a frame, a draw on a
     * canvas begun round it that ends whatever the call throws; whether the backdrop it ran on
     * was kept. */
    bool call(TitleBackdropSlot& slot, FakeBackdropPart part) {
        canvas.begin(device, identity);
        bool kept = false;
        try {
            kept = slot.run(darkLegacy, [&](TitleBackdrop& backdrop) {
                switch (part) {
                case FakeBackdropPart::Prepare: backdrop.prepare(device); break;
                case FakeBackdropPart::Scene: backdrop.drawScene(scene, view); break;
                case FakeBackdropPart::Draw: backdrop.draw(frame, view); break;
                }
            });
        } catch (...) {
            canvas.end(); // what Dark Legacy's own throws goes on
            throw;
        }
        canvas.end();
        return kept;
    }
};

} // namespace

TEST_CASE("the title backdrop slot draws the chosen backdrop, and Dark Legacy's for its own id, "
          "an id no offer names, or a backdrop that fails",
          "[game][title][title-backdrop-slot]") {
    SlotFixture fixture;
    TitleBackdropSlot slot;

    // The backdrop chosen opens and draws.
    fixture.open(slot, "fake");
    CHECK(slot.shown() == "fake");
    CHECK(slot.backdrop(fixture.darkLegacy).id() == "fake");
    CHECK(&slot.backdrop(fixture.darkLegacy) != &fixture.darkLegacy);
    CHECK(slot.holding());
    REQUIRE(fixture.backdrops.opened == std::vector<std::string>{"fake"});
    CHECK(fixture.call(slot, FakeBackdropPart::Draw));
    CHECK(fixture.backdrops.record.count("fake", FakeBackdropPart::Draw) == 1);
    CHECK(fixture.darkLegacyRecord.calls.empty());

    // Dark Legacy's own id opens nothing and asks the catalog nothing, so a title in the base
    // game's backdrop never looks for an expansion's files; opening it lets the backdrop held go.
    const u32 asked = fixture.backdrops.asks;
    CHECK(test::warningsWhile([&] { fixture.open(slot, kDarkLegacyTitleBackdrop); }).empty());
    CHECK(fixture.backdrops.asks == asked);
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK(&slot.backdrop(fixture.darkLegacy) == &fixture.darkLegacy);
    CHECK_FALSE(slot.holding());
    CHECK(fixture.backdrops.record.destroyed() == std::vector<std::string>{"fake"});
    // An id no expansion offers is looked for among the offers, and opens nothing without a word.
    CHECK(test::warningsWhile([&] { fixture.open(slot, "future"); }).empty());
    CHECK(fixture.backdrops.asks == asked + 1);
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK(fixture.backdrops.opened == std::vector<std::string>{"fake"});

    // A backdrop offered that cannot be drawn is still asked for, so that its opener says why;
    // the slot adds no word of its own, and Dark Legacy's draws in its place.
    CHECK(test::warningsWhile([&] { fixture.open(slot, "gone"); }).empty());
    CHECK(fixture.backdrops.opened == std::vector<std::string>{"fake", "gone"});
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK(fixture.call(slot, FakeBackdropPart::Draw));
    CHECK(fixture.darkLegacyRecord.count(kDarkLegacyTitleBackdrop, FakeBackdropPart::Draw) == 1);

    // One whose opening throws is Dark Legacy's too, with one word from the slot.
    fixture.backdrops.throwing = {"other"};
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { fixture.open(slot, "other"); });
    CHECK(warnings == std::vector<std::string>{"Title screen: the other background did not open "
                                               "(the fake background would not open); drawing "
                                               "Dark Legacy's"});
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK_FALSE(slot.unsettled("other"));

    // Without a catalog every id is Dark Legacy's.
    slot.open(nullptr, "fake", fixture.device);
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK(fixture.backdrops.opened.size() == 3);
}

TEST_CASE("a title backdrop that fails to open is not asked for again until the id changes",
          "[game][title][title-backdrop-slot]") {
    SlotFixture fixture;
    TitleBackdropSlot slot;
    fixture.open(slot, "gone");
    const std::vector<std::string> warnings = test::warningsWhile([&] {
        for (s32 step = 0; step < 3; ++step) {
            CHECK_FALSE(slot.unsettled("gone"));
            fixture.settle(slot, "gone");
        }
    });
    CHECK(warnings.empty());
    CHECK(fixture.backdrops.opened == std::vector<std::string>{"gone"});
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);

    // Another choice is asked for at the next step, and the failing one again only once it is
    // chosen anew.
    REQUIRE(slot.unsettled("fake"));
    fixture.settle(slot, "fake");
    CHECK(slot.shown() == "fake");
    fixture.settle(slot, "gone");
    CHECK(fixture.backdrops.opened == std::vector<std::string>{"gone", "fake", "gone"});
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK(fixture.backdrops.record.destroyed() == std::vector<std::string>{"fake"});
}

TEST_CASE("a changed title backdrop waits for a settle; opening asks for nothing",
          "[game][title][title-backdrop-slot]") {
    SlotFixture fixture;
    TitleBackdropSlot slot;
    fixture.open(slot, "fake");
    // The title's opening leaves its first step nothing to settle.
    CHECK_FALSE(slot.unsettled("fake"));

    // Another choice leaves the backdrop drawn as it is until a step settles the slot.
    CHECK(slot.unsettled("other"));
    fixture.call(slot, FakeBackdropPart::Draw);
    CHECK(slot.unsettled("other"));
    CHECK(slot.shown() == "fake");
    CHECK(fixture.backdrops.record.destroyed().empty());
    CHECK(fixture.backdrops.opened == std::vector<std::string>{"fake"});

    // The step lets the old backdrop go first, so that its art has gone before the new one
    // takes its own.
    fixture.settle(slot, "other");
    CHECK(slot.shown() == "other");
    CHECK(fixture.backdrops.record.destroyed() == std::vector<std::string>{"fake"});
    CHECK(fixture.backdrops.opened == std::vector<std::string>{"fake", "other"});
    CHECK_FALSE(slot.unsettled("other"));

    // Back to Dark Legacy's, which opens nothing and asks the catalog nothing.
    REQUIRE(slot.unsettled(kDarkLegacyTitleBackdrop));
    const u32 asked = fixture.backdrops.asks;
    fixture.settle(slot, kDarkLegacyTitleBackdrop);
    CHECK(fixture.backdrops.asks == asked);
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK(fixture.backdrops.record.destroyed() == std::vector<std::string>{"fake", "other"});
    CHECK_FALSE(slot.unsettled(kDarkLegacyTitleBackdrop));
    CHECK_FALSE(slot.holding());
}

TEST_CASE("a title backdrop that throws is retired, and Dark Legacy's draws on",
          "[game][title][title-backdrop-slot]") {
    const FakeBackdropPart part =
        GENERATE(FakeBackdropPart::Prepare, FakeBackdropPart::Scene, FakeBackdropPart::Draw);
    CAPTURE(static_cast<s32>(part));
    SlotFixture fixture;
    fixture.backdrops.throwsIn = part;
    TitleBackdropSlot slot;
    fixture.open(slot, "fake");
    REQUIRE(slot.shown() == "fake");

    // Whatever call it throws in, the slot catches it, says so in one line and tells the caller
    // the backdrop it ran on is gone.
    bool kept = true;
    std::vector<std::string> warnings =
        test::warningsWhile([&] { kept = fixture.call(slot, part); });
    CHECK_FALSE(kept);
    CHECK(warnings == std::vector<std::string>{"Title screen: the fake background failed (the "
                                               "fake background broke); drawing Dark Legacy's "
                                               "for the rest of the title"});
    REQUIRE(fixture.backdrops.record.calls.size() == 1);
    CHECK(fixture.backdrops.record.calls.front().part == part);
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK(&slot.backdrop(fixture.darkLegacy) == &fixture.darkLegacy);
    // It is kept until a step lets it go, since the frames in flight may still draw with it.
    CHECK(fixture.backdrops.record.destroyed().empty());
    CHECK(slot.holding());
    CHECK(slot.unsettled("fake"));

    // Dark Legacy's takes every call after it, without another word.
    warnings = test::warningsWhile([&] {
        CHECK(fixture.call(slot, FakeBackdropPart::Prepare));
        CHECK(fixture.call(slot, FakeBackdropPart::Draw));
    });
    CHECK(warnings.empty());
    CHECK(fixture.darkLegacyRecord.count(kDarkLegacyTitleBackdrop, FakeBackdropPart::Draw) == 1);
    CHECK(fixture.backdrops.record.calls.size() == 1);

    // The next step, once the device has idled, lets it go and does not open it again while the
    // choice stands.
    fixture.device.waitIdle();
    fixture.settle(slot, "fake");
    CHECK(fixture.backdrops.record.destroyed() == std::vector<std::string>{"fake"});
    CHECK(fixture.backdrops.record.idleWaitsAtLetGo == std::vector<u32>{1});
    CHECK_FALSE(slot.unsettled("fake"));
    CHECK_FALSE(slot.holding());
    CHECK(fixture.backdrops.opened == std::vector<std::string>{"fake"});

    // What Dark Legacy's own backdrop throws goes on: it is the game's, and is never retired.
    fixture.darkLegacy.throwsIn = FakeBackdropPart::Draw;
    CHECK_THROWS_AS(fixture.call(slot, FakeBackdropPart::Draw), std::runtime_error);
}

TEST_CASE("closing the title backdrop slot lets its backdrops go",
          "[game][title][title-backdrop-slot]") {
    SlotFixture fixture;
    TitleBackdropSlot slot;
    // The backdrop drawn goes as the slot closes.
    fixture.open(slot, "fake");
    slot.close();
    CHECK(fixture.backdrops.record.destroyed() == std::vector<std::string>{"fake"});
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK_FALSE(slot.holding());

    // So does one retired in a frame that no step has let go yet.
    fixture.backdrops.throwsIn = FakeBackdropPart::Draw;
    fixture.open(slot, "other");
    CHECK(test::warningsWhile([&] { fixture.call(slot, FakeBackdropPart::Draw); }).size() == 1);
    REQUIRE(fixture.backdrops.record.destroyed().size() == 1);
    slot.close();
    CHECK(fixture.backdrops.record.destroyed() == std::vector<std::string>{"fake", "other"});

    // A closed slot holds no catalog either: settling it opens nothing.
    fixture.settle(slot, "fake");
    CHECK(slot.shown() == kDarkLegacyTitleBackdrop);
    CHECK(fixture.backdrops.opened == std::vector<std::string>{"fake", "other"});
}
