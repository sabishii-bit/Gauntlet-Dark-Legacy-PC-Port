#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/characters/ClassData.h"
#include "game/characters/Progression.h"

namespace gdl {
class NativeStateDigest;
}

namespace gdl::game {

inline constexpr usize kCharacterNameLength = 6;

/** Live campaign state follows the party through play, management and the shop.
 * Inactive records stay on disk. A blank key is the unmodified native campaign. */
struct LFCareer {
    bool operator==(const LFCareer&) const = default;
    std::string key;
    std::array<std::vector<std::string>, kClassCount> completed{};
    bool sumnerStarted = false;
    bool resumed = false;

    template <class Visitor> friend void visitNativeState(Visitor& digest, const LFCareer& value) {
        if (!value.key.empty()) {
            digest.template fields<4>(value);
        }
    }
};

/** One saved character: a name, its current class and costume, and progress with each class. */
struct CharacterSave {
    bool operator==(const CharacterSave&) const = default;
    std::string name;
    s32 character = 0; ///< class index
    s32 color = 0;
    u16 classUnlock = 0; ///< legacy reward history, imported into the shared unlock profile
    s32 gold = 0;        ///< the selected class's live wallet
    s32 levelTotal = 0;
    bool autoAttack = true;    ///< native control_autoattack belongs to the name, not the class
    std::vector<s32> helpSeen; ///< the help messages already shown to it, in order
    std::vector<std::string> moviesSeen; ///< legacy saves only; never gates level-entry movies
    /** Sumner has told it, back in the tower after Garm, that his gateways have woken: once to
     * each character, whatever class it plays. */
    bool gatewaysAnnounced = false;
    std::array<ClassProgress, kClassCount> classes{};

    LFCareer campaign{};

    const ClassProgress& progress() const { return classes[static_cast<usize>(character)]; }
    ClassProgress& progress() { return classes[static_cast<usize>(character)]; }
    s32 experience() const { return progress().experience; }

    /** Banks the current class's wallet and restores the selected class's own balance. */
    void selectClass(s32 next);

    /** The current class's health, full for a class never played. */
    s32 health() const { return progress().health > 0 ? progress().health : kStartingHealth; }

    std::string toJson() const;

    /** Throws FormatError on malformed text. */
    static CharacterSave fromJson(std::string_view text, std::string_view campaign = {});
};

/** What a slot holds, without reading the whole save. */
struct SaveSlotInfo {
    bool exists = false;
    bool occupied = false; ///< a file exists, even when corrupt and not loadable
    std::string name;
    s32 character = 0;
    s32 color = 0;
    bool resumed = false;
};

/**
 * The numbered save files in one directory, standing in for the original's memory card: a
 * fixed number of slots, each empty or holding one character.
 */
class SaveSlots {
public:
    void selectCampaign(std::string key);
    const std::string& campaign() const { return m_campaign; }
    std::string label(usize index) const;
    bool canSave(usize index, std::optional<usize> source) const;
    void begin(CharacterSave& save) const;

    /** Points at `directory` (created when missing) and lists its slots; false when it
     * cannot be created. What was read from the same directory before is kept for the next
     * listing; the unlock profile is read again. */
    bool open(const std::filesystem::path& directory, usize count);

    /** Re-reads the slot listing from disk: the files whose time or size changed since they
     * were last read, those that could not be opened then, and those written here since. */
    void refresh();

    bool opened() const { return !m_directory.empty(); }
    usize count() const { return m_slots.size(); }
    const SaveSlotInfo& slot(usize index) const { return m_slots[index]; }
    bool anySaved() const;
    std::filesystem::path path(usize index) const;
    const std::filesystem::path& directory() const { return m_directory; }

    /** Reads a slot; nothing when it is empty, or (with a warning) unreadable. */
    std::optional<CharacterSave> load(usize index) const;

    /** Writes a slot; false (with a warning) when the file cannot be written. */
    bool write(usize index, const CharacterSave& save);

    /** Installation-wide class availability, independent of the character being selected.
     * Opening/refreshing imports old saves without rewriting them. */
    u16 classUnlocks() const { return m_classUnlocks; }
    /** Monotonically merges and atomically persists rewards, even without a character slot. */
    bool unlockClasses(u16 mask);
    /** Takes rewards away again, for the developer console: from the profile and from the
     * characters' own records, which would bring them back. False when a file stayed as it
     * was; the session keeps the change. */
    bool lockClasses(u16 mask);

private:
    /** A slot's file as it was when last read, and what it held. */
    struct ReadFile {
        std::filesystem::file_time_type written;
        std::uintmax_t size = 0;
        SaveSlotInfo info; ///< occupied: read through, even if it did not parse; else nothing kept
        u16 classUnlock = 0;
    };

    std::string m_campaign;
    std::filesystem::path m_directory;
    std::vector<SaveSlotInfo> m_slots;
    std::vector<ReadFile> m_read; ///< beside m_slots; never digested
    u16 m_classUnlocks = 0;
};

void visitNativeState(NativeStateDigest& digest, const CharacterSave& value);

} // namespace gdl::game
