#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/scenes/PlayScene.h"
#include "game/shop/ShopSession.h"

namespace gdl::game {

/** One character of a scenario's party, named by the asset codes a save would carry. */
struct ScenarioMember {
    s32 player = 0;
    std::string classCode = "WAR";
    std::string colorCode = "YEL";
    std::string name = "TEST";
    s32 level = 1;
    StatBlock statBonuses;     ///< permanent bought bonuses, before the displayed stat cap
    s32 promotedLevel = -1;    ///< an earlier award stages a tower-return promotion
    std::vector<s32> crystals; ///< per realm, as many as given
    s32 gold = 0;
    LifetimeStats lifetime;
    s32 health = 0; ///< none leaves it full
    s32 keys = 0;
    s32 slot = -1;            ///< the save slot the character is kept in; none when negative
    f32 turbo = 0.0f;         ///< what its turbo meter starts with
    std::vector<s32> potions; ///< the kind of each carried
    std::vector<PowerupSlot> powerups; ///< carried and worn
    std::vector<s32> legends;          ///< the legend items carried, by the realm of their boss
    std::vector<s32> runes;            ///< installed runestones, indexed from zero
    /** Installed window pieces, tower realm order 1..8; 9 and 10 are the victories over Skorne
     * and 11 the one over Garm, which wakes Sumner's gateways. */
    std::vector<s32> shards;
    std::vector<s32> gargoylePieces; ///< serpent, eagle and lion collection counts
    std::vector<s32> newRunes;       ///< awaiting the return ceremony
    std::vector<s32> newShards;
    std::vector<std::string> beaten; ///< levels beaten, by exit tag ("g1"): the tower opens
                                     ///< each realm's next portal by the one before
};

/** A map another game brought, to open onto as the console's goto opens it once the tower is
 * up: for a party that comes to that game's own tower as if back from one of its stages. */
struct ScenarioVisit {
    std::string map;           ///< the map's name, as the console's `list maps` gives it
    std::string from;          ///< the stage of that game the party comes back from; none if empty
    std::vector<s32> obelisks; ///< that game's obelisks every member holds, indexed from zero
    std::vector<s32> shards;   ///< and its shards
    std::vector<s32> runestones; ///< and its runestones
    /** That stage was the game's last, just won, and its ending plays: in its tower as that
     * opens, or as movies before it does. */
    bool ending = false;
};

/**
 * A described start for testing: the party to bring into the tower, where they stand and
 * whether Sumner's welcome plays, read from a JSON file so a session can open straight onto
 * the moment under test instead of walking there through the title and select screens.
 */
struct Scenario {
    std::vector<ScenarioMember> party;
    PlayOptions tower;
    std::string level;       ///< the level to open onto, such as G1; none is the tower
    bool afterLevel = false; ///< tally/shop preview before returning to the tower
    bool ending = false;     ///< play the final boss's movie before its normal results/save flow
    ShopVisit shopVisit = ShopVisit::Level;
    std::vector<LevelResults> results;
    std::optional<ScenarioVisit> visit; ///< none stays in the tower

    /** Throws FormatError on malformed text, an unknown class or colour, or an empty party. */
    static Scenario fromJson(std::string_view text);
    /** Reads and parses a file; throws FileError or FormatError. */
    static Scenario load(const std::filesystem::path& file);

    /** The party as the select screen would hand it over. */
    std::vector<PartyMember> partyMembers() const;
};

} // namespace gdl::game
