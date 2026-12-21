#include <array>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "expansions/dreamcast/level/LegendsDreamcastSecretClassStrategy.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"
#include "game/characters/CharacterSave.h"
#include "game/characters/ClassData.h"
#include "game/characters/Progression.h"
#include "game/level/ImportedChallenge.h"

namespace {
using namespace gdl;
using namespace gdl::game;

CharacterSave member(s32 character, s32 experience) {
    CharacterSave save;
    save.character = character;
    save.progress().experience = experience;
    return save;
}

TEST_CASE("The Dreamcast's level 25 is Dark Legacy's 42,000 experience",
          "[legends][dreamcast][secret-classes]") {
    CHECK(levelExperience(LegendsDreamcastSecretClassStrategy::kPromotionLevel) == 42000);
    CHECK(experienceLevel(41999) == 24);
    CHECK(experienceLevel(42000) == 25);
}

TEST_CASE("A Dreamcast Warrior unlocks the Minotaur at 42,000 experience and not before",
          "[legends][dreamcast][secret-classes]") {
    LegendsDreamcastSecretClassStrategy strategy;
    auto warrior = member(kWarriorClass, 41999);
    CHECK(LegendsDreamcastSecretClassStrategy::earnedBy(warrior) == 0);
    CHECK_FALSE(strategy.observe(0, warrior));
    warrior.progress().experience = 42000;
    CHECK(LegendsDreamcastSecretClassStrategy::earnedBy(warrior) == 0x001);
    CHECK(strategy.observe(0, warrior) == ImportedClassUnlock{.player = 0, .mask = 0x001});
    CHECK_FALSE(strategy.observe(0, warrior));
    CHECK(strategy.observe(1, warrior) == ImportedClassUnlock{.player = 1, .mask = 0x001});
}

TEST_CASE("Each Dreamcast starting class at level 25 unlocks its Dark Legacy partner",
          "[legends][dreamcast][secret-classes]") {
    struct Pair {
        s32 base;
        s32 partner;
        u16 mask;
    };
    constexpr std::array<Pair, 4> kPairs{{{kWarriorClass, kMinotaurClass, 0x001},
                                          {kValkyrieClass, kFalconessClass, 0x002},
                                          {kWizardClass, kJackalClass, 0x004},
                                          {kArcherClass, kTigressClass, 0x008}}};
    LegendsDreamcastSecretClassStrategy strategy;
    s32 seat = 0;
    for (const auto& pair : kPairs) {
        CAPTURE(pair.base);
        CHECK(classUnlockMask(pair.partner) == pair.mask);
        const auto save = member(pair.base, levelExperience(25));
        CHECK(LegendsDreamcastSecretClassStrategy::partnerOf(save) == pair.mask);
        CHECK(strategy.observe(seat, save) ==
              ImportedClassUnlock{.player = seat, .mask = pair.mask});
        ++seat;
    }
}

TEST_CASE("No other Dreamcast class unlocks anything, even at level 99",
          "[legends][dreamcast][secret-classes]") {
    LegendsDreamcastSecretClassStrategy strategy;
    for (s32 character = kDwarfClass; character < kClassCount; ++character) {
        CAPTURE(character);
        const auto save = member(character, levelExperience(kMaxLevel));
        CHECK(LegendsDreamcastSecretClassStrategy::partnerOf(save) == 0);
        CHECK(LegendsDreamcastSecretClassStrategy::earnedBy(save) == 0);
        CHECK_FALSE(strategy.observe(0, save));
    }
    const auto warrior = member(kWarriorClass, levelExperience(kMaxLevel));
    CHECK_FALSE(strategy.observe(-1, warrior));
    CHECK_FALSE(strategy.observe(LegendsPortalVisitor::kSeats, warrior));
}

TEST_CASE("A Dreamcast secret class already in the profile unlocks without an announcement",
          "[legends][dreamcast][secret-classes]") {
    const auto valkyrie = member(kValkyrieClass, levelExperience(30));
    const std::array<const CharacterSave*, 1> party{&valkyrie};
    LegendsDreamcastSecretClassStrategy strategy;
    strategy.open(party, 0x002);
    CHECK_FALSE(strategy.mayUnlock());
    const auto unlock = strategy.observe(2, valkyrie);
    REQUIRE(unlock);
    CHECK(*unlock == ImportedClassUnlock{.player = 2, .mask = 0x002});
    u16 known = 0x002;
    CHECK_FALSE(unlock->announcedTo(known));
    u16 fresh = 0x001;
    CHECK(unlock->announcedTo(fresh));
}

TEST_CASE("A Dreamcast level may unlock a class only while a member can still earn a missing one",
          "[legends][dreamcast][secret-classes]") {
    const auto wizard = member(kWizardClass, 0);
    const auto dwarf = member(kDwarfClass, levelExperience(kMaxLevel));
    const std::array<const CharacterSave*, 3> party{&wizard, &dwarf, nullptr};
    LegendsDreamcastSecretClassStrategy strategy;
    CHECK_FALSE(strategy.mayUnlock());
    strategy.open(party, 0x1fb);
    CHECK(strategy.mayUnlock());
    strategy.open(party, 0x004);
    CHECK_FALSE(strategy.mayUnlock());
    strategy.open(party, 0);
    CHECK(strategy.mayUnlock());
    auto grown = wizard;
    grown.progress().experience = levelExperience(25);
    CHECK(strategy.observe(1, grown) == ImportedClassUnlock{.player = 1, .mask = 0x004});
    CHECK_FALSE(strategy.mayUnlock());
}
} // namespace
