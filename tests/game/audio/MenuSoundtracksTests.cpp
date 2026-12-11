#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

#include "FakeSoundtracks.h"
#include "game/audio/LevelSoundtracks.h"
#include "game/audio/MenuSoundtracks.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** Soundtracks whose level tracks never open, counting every ask about a level. */
class TracklessLevels final : public LevelSoundtracks {
public:
    std::vector<SoundtrackOffer> offers(std::string_view /*level*/) override {
        ++offerAsks;
        return {test::FakeSoundtracks::usable("fake")};
    }
    std::shared_ptr<StreamSource> open(std::string_view /*id*/,
                                       std::string_view /*level*/) override {
        ++opens;
        return nullptr;
    }
    std::vector<SoundtrackOffer> titleOffers() override {
        return {test::FakeSoundtracks::usable("fake")};
    }
    std::shared_ptr<StreamSource> openTitle(std::string_view /*id*/) override {
        return std::make_shared<test::ToneTrack>();
    }
    SelectionMusic openSelection(std::string_view /*id*/) override { return {}; }

    u32 offerAsks = 0;
    u32 opens = 0;
};

/** The offer of `id` among `offers`; fails the test without one. */
SoundtrackOffer offerOf(const std::vector<SoundtrackOffer>& offers, std::string_view id) {
    const auto found = std::ranges::find(offers, id, &SoundtrackOffer::id);
    REQUIRE(found != offers.end());
    return *found;
}
} // namespace

TEST_CASE("main menu music that would not open is offered without it and asked for no more",
          "[menu-soundtracks]") {
    test::FakeSoundtracks tracks;
    tracks.titles = {test::FakeSoundtracks::usable("fake"), test::FakeSoundtracks::usable("other")};
    tracks.refused = "fake";
    MenuSoundtracks menu(tracks);
    CHECK(offerOf(menu.titleOffers(), "fake").usable());
    CHECK(menu.openTitle("fake") == nullptr);
    CHECK(tracks.opened == std::vector<std::string>{"fake"});
    // From then on it is offered without its track, and opening it asks nothing underneath.
    const auto offers = menu.titleOffers();
    CHECK(offerOf(offers, "fake").installed);
    CHECK_FALSE(offerOf(offers, "fake").usable());
    CHECK(offerOf(offers, "other").usable());
    CHECK(menu.openTitle("fake") == nullptr);
    CHECK(tracks.opened == std::vector<std::string>{"fake"});
    CHECK(tracks.titleAsks == 2); // each offer asked of the soundtracks underneath
    // Music that opens is opened afresh at every ask.
    CHECK(menu.openTitle("other") != nullptr);
    CHECK(menu.openTitle("other") != nullptr);
    CHECK(tracks.opened == std::vector<std::string>{"fake", "other", "other"});
    CHECK(offerOf(menu.titleOffers(), "other").usable());
}

TEST_CASE("main menu music whose opening throws passes the throw on and is asked for no more",
          "[menu-soundtracks]") {
    test::FakeSoundtracks tracks;
    tracks.titles = {test::FakeSoundtracks::usable("fake")};
    tracks.throwing = "fake";
    MenuSoundtracks menu(tracks);
    CHECK_THROWS_AS(menu.openTitle("fake"), std::runtime_error);
    CHECK_FALSE(offerOf(menu.titleOffers(), "fake").usable());
    CHECK(menu.openTitle("fake") == nullptr);
    CHECK(tracks.opened == std::vector<std::string>{"fake"});
}

TEST_CASE("the levels ask the soundtracks underneath as before, a track that would not open "
          "included",
          "[menu-soundtracks]") {
    TracklessLevels levels;
    MenuSoundtracks menu(levels);
    CHECK(menu.offers("B1") == std::vector<SoundtrackOffer>{test::FakeSoundtracks::usable("fake")});
    CHECK(menu.open("fake", "B1") == nullptr);
    CHECK(menu.open("fake", "B1") == nullptr);
    CHECK(levels.offerAsks == 1);
    CHECK(levels.opens == 2);
    // A level's refusal is none of the main menu's.
    CHECK(offerOf(menu.titleOffers(), "fake").usable());
    CHECK(menu.openTitle("fake") != nullptr);
}

TEST_CASE("character selection music that would not open, or threw, is asked for no more and "
          "stays its soundtrack's own",
          "[menu-soundtracks]") {
    test::FakeSoundtracks tracks;
    tracks.ownSelection = {"fake", "loud", "boom"};
    tracks.refusedSelection = "fake";
    tracks.throwingSelection = "boom";
    MenuSoundtracks menu(tracks);
    for (s32 ask = 0; ask < 2; ++ask) {
        CAPTURE(ask);
        const SelectionMusic refused = menu.openSelection("fake");
        CHECK(refused.own);
        CHECK(refused.track == nullptr);
    }
    CHECK(tracks.selectionsOpened == std::vector<std::string>{"fake"});
    CHECK_THROWS_AS(menu.openSelection("boom"), std::runtime_error);
    const SelectionMusic thrown = menu.openSelection("boom");
    CHECK(thrown.own);
    CHECK(thrown.track == nullptr);
    CHECK(tracks.selectionsOpened == std::vector<std::string>{"fake", "boom"});
    // Music that opens is opened afresh at every ask, and a soundtrack with none of its own is
    // asked each time, which costs it nothing.
    CHECK(menu.openSelection("loud").track != nullptr);
    CHECK(menu.openSelection("loud").track != nullptr);
    CHECK_FALSE(menu.openSelection("plain").own);
    CHECK_FALSE(menu.openSelection("plain").own);
    CHECK(tracks.selectionsOpened ==
          std::vector<std::string>{"fake", "boom", "loud", "loud", "plain", "plain"});
}

TEST_CASE("the main menu's refusals and character selection's are kept apart",
          "[menu-soundtracks]") {
    test::FakeSoundtracks tracks;
    tracks.titles = {test::FakeSoundtracks::usable("fake"), test::FakeSoundtracks::usable("other")};
    tracks.ownSelection = {"fake", "other"};
    tracks.refused = "fake";
    tracks.refusedSelection = "other";
    MenuSoundtracks menu(tracks);
    CHECK(menu.openTitle("fake") == nullptr);
    CHECK(menu.openSelection("other").track == nullptr);
    // Each refusal is its own screen's: the other screen's music is still opened.
    CHECK(menu.openSelection("fake").track != nullptr);
    CHECK(menu.openTitle("other") != nullptr);
    CHECK(offerOf(menu.titleOffers(), "other").usable());
    CHECK_FALSE(offerOf(menu.titleOffers(), "fake").usable());
}
