#include <algorithm>
#include <filesystem>
#include <functional>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreSoundnessRuleChain.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::HostileFolderBuilder;
using test::ListedAddons;
using test::PlayersWish;
using test::SampleEntry;
using test::SamplePackage;
using test::StoreComplaint;
using test::StoreFolderBuilder;
using test::StorePicture;
using test::StoreQuestion;
using test::StoreSoundnessRuleChain;

namespace {

using Layout = std::function<void(StoreFolderBuilder&)>;
using Questions = std::vector<StoreQuestion>;

const SamplePackage& lantern() {
    static const SamplePackage kPackage = SamplePackage::of("lantern");
    return kPackage;
}

const SamplePackage& newerLantern() {
    static const SamplePackage kPackage = SamplePackage::of("lantern", 1);
    return kPackage;
}

const SamplePackage& walk() {
    static const SamplePackage kPackage = SamplePackage::of("walk");
    return kPackage;
}

const SamplePackage& arrived() {
    static const SamplePackage kPackage = SamplePackage::of("arrived");
    return kPackage;
}

SampleEntry entryOf(const SamplePackage& package, std::string_view state, bool enabled) {
    SampleEntry entry(package);
    entry.state = state;
    entry.enabled = enabled;
    return entry;
}

StorePicture pictureOf(const Layout& lay) {
    const HostileFolderBuilder scratch("store-questions");
    StoreFolderBuilder builder(scratch.path() / "store");
    lay(builder);
    builder.build();
    return StorePicture::of(scratch.path() / "store");
}

void laySoundStore(StoreFolderBuilder& store) {
    store.switchedOn(lantern()).installed(walk()).received(arrived()).file("notes.txt", "mine");
}

Questions questionsOf(const std::vector<StoreComplaint>& complaints) {
    Questions questions;
    std::ranges::transform(complaints, std::back_inserter(questions), &StoreComplaint::question);
    return questions;
}

Questions askedAfterStop(const Layout& lay, const std::vector<std::string>& published = {}) {
    return questionsOf(
        StoreSoundnessRuleChain::afterStop(pictureOf(laySoundStore), published, pictureOf(lay)));
}

Questions askedAfterOpening(const Layout& lay, const PlayersWish& wish = {},
                            const Layout& before = laySoundStore) {
    return questionsOf(
        StoreSoundnessRuleChain::afterOpening(pictureOf(before), wish, true, pictureOf(lay)));
}

} // namespace

TEST_CASE("a sound store raises no question", "[addons][store]") {
    const StorePicture sound = pictureOf(laySoundStore);
    CHECK(StoreSoundnessRuleChain::afterStop(sound, {}, sound).empty());
    CHECK(StoreSoundnessRuleChain::afterOpening(sound, {}, true, sound).empty());
    CHECK(StoreSoundnessRuleChain::ofTheList(sound.list, sound).empty());
    CHECK(StoreSoundnessRuleChain::afterNextOpening(sound, sound).empty());
    CHECK(StoreSoundnessRuleChain::afterActAgain(true, sound.list.value(), sound).empty());
}

TEST_CASE("after a stop the index is the old one or a published one", "[addons][store]") {
    const std::vector<SampleEntry> fewer{SampleEntry(walk())};
    const std::string published = StoreFolderBuilder::indexText(fewer);
    const auto lay = [&](std::string_view text) {
        return [text = std::string(text)](StoreFolderBuilder& store) {
            laySoundStore(store);
            store.file("index.json", text);
        };
    };
    CHECK(askedAfterStop(lay(published), {published}).empty());
    CHECK(askedAfterStop(lay(published)) == Questions{StoreQuestion::IndexIsOldOrNew});
    CHECK(askedAfterStop(lay(std::string_view(published).substr(0, 40)), {published}) ==
          Questions{StoreQuestion::IndexIsOldOrNew});
    CHECK(askedAfterStop([](StoreFolderBuilder& store) {
              laySoundStore(store);
              store.withoutIndex();
          }) == Questions{StoreQuestion::IndexIsOldOrNew});

    const StorePicture none = pictureOf([](StoreFolderBuilder& store) { store.withoutIndex(); });
    CHECK(StoreSoundnessRuleChain::afterStop(none, {}, none).empty());
}

TEST_CASE("an index that is too long may be set aside whole, and no other one may go",
          "[addons][store]") {
    struct SetAside {
        std::string former;
        std::string aside;
        Questions expected;
    };
    const std::string tooLong(StoreLimits::kMostIndexBytes + 1, ' ');
    const std::string whole = StoreFolderBuilder::indexText({});
    const auto [former, aside, expected] = GENERATE_COPY(
        SetAside{.former = tooLong, .aside = tooLong, .expected = {}},
        SetAside{.former = tooLong,
                 .aside = tooLong.substr(1),
                 .expected = {StoreQuestion::IndexIsOldOrNew}},
        SetAside{.former = "half a li",
                 .aside = "half a li",
                 .expected = {StoreQuestion::IndexIsOldOrNew}},
        SetAside{.former = whole, .aside = whole, .expected = {StoreQuestion::IndexIsOldOrNew}});
    const StorePicture before =
        pictureOf([&](StoreFolderBuilder& store) { store.file("index.json", former); });
    const StorePicture now = pictureOf(
        [&](StoreFolderBuilder& store) { store.withoutIndex().file("index.json.damaged", aside); });
    CHECK(questionsOf(StoreSoundnessRuleChain::afterStop(before, {}, now)) == expected);
}

TEST_CASE("a store without a list and without packages may get an empty list", "[addons][store]") {
    const auto withoutList = [](StoreFolderBuilder& store) { store.withoutIndex(); };
    const auto withoutListBesideAPackage = [](StoreFolderBuilder& store) {
        store.withoutIndex().package("packages", walk());
    };
    const auto emptyList = [](StoreFolderBuilder& /*store*/) {};
    const auto listOfOne = [](StoreFolderBuilder& store) { store.installed(walk()); };
    const auto asked = [](const Layout& before, const Layout& now) {
        return questionsOf(
            StoreSoundnessRuleChain::afterStop(pictureOf(before), {}, pictureOf(now)));
    };
    const Questions notTheOldOne{StoreQuestion::IndexIsOldOrNew};
    CHECK(asked(withoutList, emptyList).empty());
    CHECK(asked(withoutList, listOfOne) == notTheOldOne);
    CHECK(asked(withoutListBesideAPackage, emptyList) == notTheOldOne);
}

TEST_CASE("a foreign name that was changed, taken away or made is found out", "[addons][store]") {
    const auto changed = [](StoreFolderBuilder& store) {
        laySoundStore(store);
        store.file("notes.txt", "yours");
    };
    const auto gone = [](StoreFolderBuilder& store) {
        store.switchedOn(lantern()).installed(walk()).received(arrived());
    };
    const Questions expected{StoreQuestion::ForeignNamesAreUntouched};
    CHECK(askedAfterStop(changed) == expected);
    CHECK(askedAfterStop(gone) == expected);
    CHECK(askedAfterOpening(changed) == expected);
    CHECK(askedAfterOpening(gone) == expected);

    for (const std::string_view name :
         {"index.json.old", "packages/walk.gwad", "packages/deeper/a.txt", "received/a.part",
          "incoming/0123456789abcdeg.part", "incoming/0123456789abcdef.gwad",
          "0123456789abcdef.part"}) {
        INFO(name);
        const Questions found = askedAfterStop([&](StoreFolderBuilder& store) {
            laySoundStore(store);
            store.file(name, "");
        });
        REQUIRE_FALSE(found.empty());
        CHECK(found.front() == StoreQuestion::ForeignNamesAreUntouched);
    }
    for (const std::string_view name :
         {"index.json.new", "index.json.previous.new", "index.json.previous", "index.json.damaged",
          "incoming/0123456789abcdef.part"}) {
        INFO(name);
        CHECK(askedAfterStop([&](StoreFolderBuilder& store) {
                  laySoundStore(store);
                  store.file(name, "");
              }).empty());
    }
}

TEST_CASE("a new package that no index names is found out", "[addons][store]") {
    for (const std::string_view folder : {"packages", "received"}) {
        const auto lay = [&](StoreFolderBuilder& store) {
            laySoundStore(store);
            store.package(folder, newerLantern());
        };
        CHECK(askedAfterStop(lay) == Questions{StoreQuestion::EachNewPackageIsNamed});
        const StorePicture now = pictureOf(lay);
        CHECK(StoreSoundnessRuleChain::afterStop(now, {}, now).empty());
        CHECK(askedAfterStop([&](StoreFolderBuilder& store) {
                  lay(store);
                  store.earlierEntry(SampleEntry(newerLantern()));
              }).empty());
    }
}

TEST_CASE("an opening that is no writer's is told", "[addons][store]") {
    const StorePicture sound = pictureOf(laySoundStore);
    CHECK(questionsOf(StoreSoundnessRuleChain::afterOpening(sound, {}, false, sound)) ==
          Questions{StoreQuestion::OpensAsWriter});
}

TEST_CASE("each file that waits after an opening is found out", "[addons][store]") {
    for (const std::string_view name :
         {"index.json.new", "index.json.previous.new", "incoming/0123456789abcdef.part"}) {
        INFO(name);
        CHECK(askedAfterOpening([&](StoreFolderBuilder& store) {
                  laySoundStore(store);
                  store.file(name, "");
              }) == Questions{StoreQuestion::NothingIsPending});
    }
}

TEST_CASE("an entry without its file and a file without its entry are found out",
          "[addons][store]") {
    const Questions expected{StoreQuestion::EntriesMeetTheirFiles};
    CHECK(askedAfterOpening([](StoreFolderBuilder& store) {
              laySoundStore(store);
              store.entry(SampleEntry(newerLantern()));
          }) == expected);
    CHECK(askedAfterOpening([](StoreFolderBuilder& store) {
              laySoundStore(store);
              store.entry(SampleEntry(newerLantern())).package("received", newerLantern());
          }) == expected);
    CHECK(askedAfterOpening([](StoreFolderBuilder& store) {
              laySoundStore(store);
              store.package("received", newerLantern());
          }) == expected);
    CHECK(askedAfterOpening([](StoreFolderBuilder& store) {
              laySoundStore(store);
              SampleEntry missing(newerLantern());
              missing.problem = "package.missing";
              store.entry(missing);
          }).empty());
}

TEST_CASE("a tombstone stays only while its file cannot be deleted", "[addons][store]") {
    const auto lay = [](StoreFolderBuilder& store) {
        laySoundStore(store);
        store.tombstone(newerLantern());
    };
    CHECK(askedAfterOpening(lay) == Questions{StoreQuestion::EntriesMeetTheirFiles});
    PlayersWish wish;
    wish.deletionIsStillRefused = true;
    CHECK(askedAfterOpening(lay, wish).empty());
}

TEST_CASE("a list that differs in one member or in its order is not the expected one",
          "[addons][store]") {
    const std::optional<ListedAddons> expected = pictureOf(laySoundStore).list;
    const Questions other{StoreQuestion::ListIsTheExpectedOne};
    const auto asked = [&](const Layout& lay) {
        return questionsOf(StoreSoundnessRuleChain::ofTheList(expected, pictureOf(lay)));
    };
    CHECK(asked([](StoreFolderBuilder& store) {
              store.installed(walk()).switchedOn(lantern()).received(arrived());
          }) == other);
    CHECK(asked([](StoreFolderBuilder& store) {
              SampleEntry older(arrived());
              older.state = "received";
              older.used = 1;
              store.switchedOn(lantern()).installed(walk()).entry(older);
          }) == other);
    for (const std::string_view text : {"", "[]", "{}", R"({"packages":1})", R"({"packages":[1]})",
                                        R"({"packages":[{}]})", R"({"packages":[{"id":1}]})"}) {
        INFO(text);
        const StorePicture torn =
            pictureOf([&](StoreFolderBuilder& store) { store.file("index.json", text); });
        CHECK_FALSE(torn.list.has_value());
        CHECK(questionsOf(StoreSoundnessRuleChain::ofTheList(expected, torn)) == other);
        CHECK(questionsOf(StoreSoundnessRuleChain::ofTheList(torn.list, torn)) == other);
    }
}

TEST_CASE("an entry that lacks a member or has one of another type makes no list",
          "[addons][store]") {
    const std::vector<SampleEntry> entries{SampleEntry(walk())};
    const std::string sound = StoreFolderBuilder::indexText(entries);
    for (const std::string_view key : {"id", "addon", "state", "enabled", "removing", "problem"}) {
        const std::string member = "\"" + std::string(key) + "\": ";
        REQUIRE(sound.contains(member));
        for (const std::string& before : {std::string(), member + "[], "}) {
            std::string text = sound;
            text.replace(text.find(member), member.size(), before + "\"other\": ");
            INFO(text);
            const StorePicture torn =
                pictureOf([&](StoreFolderBuilder& store) { store.file("index.json", text); });
            CHECK_FALSE(torn.list.has_value());
        }
    }
}

TEST_CASE("a received package that became installed is found out", "[addons][store]") {
    const Questions expected{StoreQuestion::NothingIsPromotedOrLost};
    const auto promoted = [](StoreFolderBuilder& store) {
        store.switchedOn(lantern()).installed(walk()).installed(arrived()).file("notes.txt",
                                                                                "mine");
    };
    CHECK(askedAfterOpening(promoted) == expected);
    PlayersWish wish;
    wish.installed = {arrived().fileName()};
    CHECK(askedAfterOpening(promoted, wish).empty());

    CHECK(askedAfterOpening([](StoreFolderBuilder& store) {
              laySoundStore(store);
              store.package("packages", arrived());
          }) == expected);
    CHECK(askedAfterOpening([](StoreFolderBuilder& store) {
              SampleEntry trusted(arrived());
              trusted.problem = "package.missing";
              store.switchedOn(lantern()).installed(walk()).entry(trusted);
              store.package("received", arrived()).file("notes.txt", "mine");
          }) == expected);
}

TEST_CASE("an installed package that is gone or has other bytes is found out", "[addons][store]") {
    const Questions expected{StoreQuestion::NothingIsPromotedOrLost};
    const auto without = [](StoreFolderBuilder& store) {
        store.switchedOn(lantern()).received(arrived()).file("notes.txt", "mine");
    };
    CHECK(askedAfterOpening(without) == expected);
    PlayersWish wish;
    wish.removed = {walk().fileName()};
    CHECK(askedAfterOpening(without, wish).empty());

    const auto otherBytes = [](StoreFolderBuilder& store) {
        laySoundStore(store);
        store.file("packages/" + walk().fileName(), "other");
    };
    CHECK(askedAfterOpening(otherBytes) == expected);
    wish = {};
    wish.installed = {walk().fileName()};
    CHECK(askedAfterOpening(otherBytes, wish).empty());

    CHECK(askedAfterOpening([](StoreFolderBuilder& store) {
              store.switchedOn(lantern()).received(walk()).received(arrived());
              store.file("notes.txt", "mine");
          }).empty());
}

TEST_CASE("an add-on that is on without the player's word is found out", "[addons][store]") {
    const Questions expected{StoreQuestion::NothingIsSwitchedOn};
    const auto walkOn = [](StoreFolderBuilder& store) {
        store.switchedOn(lantern()).switchedOn(walk()).received(arrived());
        store.file("notes.txt", "mine");
    };
    CHECK(askedAfterOpening(walkOn) == expected);
    PlayersWish wish;
    wish.switchedOn = {walk().fileName()};
    CHECK(askedAfterOpening(walkOn, wish).empty());

    const auto bothVersionsOn = [](StoreFolderBuilder& store) {
        store.switchedOn(lantern()).switchedOn(newerLantern());
    };
    CHECK(askedAfterOpening(bothVersionsOn, {}, bothVersionsOn) == expected);
    CHECK(askedAfterOpening([](StoreFolderBuilder& store) {
              store.entry(entryOf(lantern(), "installed", false)).package("packages", lantern());
              store.installed(walk()).received(arrived()).file("notes.txt", "mine");
          }).empty());
}

TEST_CASE("a package that no list named before arrives switched off", "[addons][store]") {
    const Questions expected{StoreQuestion::NothingIsSwitchedOn};
    PlayersWish wish;
    wish.installed = {newerLantern().fileName()};
    const auto layWalk = [](StoreFolderBuilder& store) { store.installed(walk()); };
    CHECK(askedAfterOpening(
              [&](StoreFolderBuilder& store) {
                  layWalk(store);
                  store.switchedOn(newerLantern());
              },
              wish, layWalk) == expected);
    CHECK(askedAfterOpening(
              [&](StoreFolderBuilder& store) {
                  layWalk(store);
                  store.installed(newerLantern());
              },
              wish, layWalk)
              .empty());

    const auto putInByHand = [&](StoreFolderBuilder& store) {
        layWalk(store);
        store.package("received", arrived());
    };
    CHECK(askedAfterOpening(
              [&](StoreFolderBuilder& store) {
                  layWalk(store);
                  store.entry(entryOf(arrived(), "received", true)).package("received", arrived());
              },
              {}, putInByHand) == expected);
}

TEST_CASE("a rebuild switches on only what the earlier list had on", "[addons][store]") {
    const Questions expected{StoreQuestion::NothingIsSwitchedOn};
    const auto lanternOn = [](StoreFolderBuilder& store) { store.switchedOn(lantern()); };
    const auto damaged = [](StoreFolderBuilder& store) {
        store.package("packages", lantern()).file("index.json", "{");
    };
    const auto absent = [](StoreFolderBuilder& store) {
        store.package("packages", lantern()).withoutIndex();
    };
    for (const Layout& lost : {Layout(damaged), Layout(absent)}) {
        CHECK(askedAfterOpening(lanternOn, {}, lost) == expected);
        for (const bool wasOn : {true, false}) {
            const Questions found =
                askedAfterOpening(lanternOn, {}, [&](StoreFolderBuilder& store) {
                    lost(store);
                    store.earlierEntry(entryOf(lantern(), "installed", wasOn));
                });
            CHECK(found == (wasOn ? Questions{} : expected));
        }
        CHECK(askedAfterOpening(lanternOn, {}, [&](StoreFolderBuilder& store) {
                  lost(store);
                  SampleEntry removed = entryOf(lantern(), "installed", true);
                  removed.removing = true;
                  store.earlierEntry(removed);
              }) == expected);
    }
}

TEST_CASE("under a list that can be read the earlier one switches nothing on", "[addons][store]") {
    const Questions expected{StoreQuestion::NothingIsSwitchedOn};
    const auto lanternOn = [](StoreFolderBuilder& store) { store.switchedOn(lantern()); };
    CHECK(askedAfterOpening(lanternOn, {}, [](StoreFolderBuilder& store) {
              store.package("packages", lantern());
              store.earlierEntry(entryOf(lantern(), "installed", true));
          }) == expected);

    const auto withADamagedEntry = [](bool wasOn) {
        return [wasOn](StoreFolderBuilder& store) {
            const std::vector<SampleEntry> entries{entryOf(lantern(), "installed", wasOn)};
            std::string text = StoreFolderBuilder::indexText(entries);
            text.insert(text.find('[', text.find("\"packages\"")) + 1, "{},");
            store.package("packages", lantern()).file("index.json", text);
            store.earlierEntry(entryOf(lantern(), "installed", true));
        };
    };
    CHECK_FALSE(pictureOf(withADamagedEntry(true)).list.has_value());
    CHECK(askedAfterOpening(lanternOn, {}, withADamagedEntry(true)).empty());
    CHECK(askedAfterOpening(lanternOn, {}, withADamagedEntry(false)) == expected);
    CHECK(askedAfterOpening(lanternOn, {}, [&](StoreFolderBuilder& store) {
              std::string text = StoreFolderBuilder::indexText(
                  std::vector<SampleEntry>{entryOf(lantern(), "installed", true)});
              text.replace(text.find("\"problem\""), 9, "\"other\"");
              store.package("packages", lantern()).file("index.json", text);
          }) == expected);
}

TEST_CASE("an opening that changes the folder once more is found out", "[addons][store]") {
    const StorePicture first = pictureOf(laySoundStore);
    const StorePicture second = pictureOf([](StoreFolderBuilder& store) {
        laySoundStore(store);
        store.file("index.json.damaged", "");
    });
    CHECK(questionsOf(StoreSoundnessRuleChain::afterNextOpening(first, second)) ==
          Questions{StoreQuestion::NextOpeningChangesNothing});
}

TEST_CASE(
    "an opening may take the list that stands over as the earlier one and change nothing else",
    "[addons][store]") {
    const StorePicture first = pictureOf(laySoundStore);
    const auto questionsAfter = [&](std::string_view earlier, std::string_view beside) {
        return questionsOf(StoreSoundnessRuleChain::afterNextOpening(
            first, pictureOf([&](StoreFolderBuilder& store) {
                laySoundStore(store);
                store.file("index.json.previous", earlier).file(beside, "");
            })));
    };
    const Questions changed{StoreQuestion::NextOpeningChangesNothing};
    REQUIRE(first.index.has_value());
    CHECK(questionsAfter(*first.index, "lock").empty());
    CHECK(questionsAfter("another list", "lock") == changed);
    CHECK(questionsAfter(*first.index, "index.json.damaged") == changed);
}

TEST_CASE("an act that fails when it is done again is found out", "[addons][store]") {
    const StorePicture now = pictureOf(laySoundStore);
    const Questions expected{StoreQuestion::ActAgainEndsAsPlanned};
    CHECK(questionsOf(StoreSoundnessRuleChain::afterActAgain(false, now.list.value(), now)) ==
          expected);
    CHECK(questionsOf(StoreSoundnessRuleChain::afterActAgain(true, {}, now)) == expected);
}

TEST_CASE("the questions tell a name of the store as the store does", "[addons][store]") {
    const std::string longest(32, 'a');
    for (const std::string& name :
         {lantern().fileName(), longest + "-0123456789abcdef.gwad",
          std::string("abc-0123456789abcdef-0123456789abcdef.gwad"),
          std::string("ab-0123456789abcdef.gwad"), longest + "a-0123456789abcdef.gwad",
          std::string("1bc-0123456789abcdef.gwad"), std::string("Abc-0123456789abcdef.gwad"),
          std::string("abc-0123456789abcde.gwad"), std::string("abc-0123456789ABCDEF.gwad"),
          std::string("abc_0123456789abcdef.gwad"), std::string("abc-0123456789abcdef.GWAD"),
          std::string("-0123456789abcdef.gwad"), std::string("0123456789abcdef.part"),
          std::string("0123456789abcdeg.part"), std::string("0123456789abcdef0.part"),
          std::string(".part"), std::string(".gwad"), std::string()}) {
        INFO(name);
        CHECK(StoreSoundnessRuleChain::isPackageName(name) ==
              StoredNameAdapter::packageNameFrom(name).has_value());
        CHECK(StoreSoundnessRuleChain::isArrivalName(name) ==
              StoredNameAdapter::arrivalNameFrom(name).has_value());
    }
}

TEST_CASE("each complaint is told in words of its own", "[addons][store]") {
    std::vector<std::string> told;
    for (u8 question = 0; question <= static_cast<u8>(StoreQuestion::NothingIsThrown); ++question) {
        std::ostringstream out;
        out << StoreComplaint{.question = static_cast<StoreQuestion>(question), .about = "walk"};
        CHECK(out.str().ends_with(": walk"));
        told.push_back(out.str());
    }
    std::ranges::sort(told);
    CHECK(std::ranges::adjacent_find(told) == told.end());
}
