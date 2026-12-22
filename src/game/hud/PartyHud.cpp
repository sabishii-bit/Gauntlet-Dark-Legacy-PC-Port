#include "game/hud/PartyHud.h"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "game/characters/Progression.h"
#include "game/combat/PowerupFlags.h"
#include "game/players/PickupVoices.h"
namespace gdl::game {
namespace {
constexpr std::string_view kHelpTextPrefix = "help";
constexpr std::string_view kStringsFile = "text/english.json";
constexpr std::string_view kSelectorMoveSound = "S_OPTMENUMOVHRZ";
constexpr std::string_view kMenuMoveSound = "S_OPTMENUMOVVRT";
constexpr std::string_view kMenuSelectSound = "S_OPTMENUSEL";

/** AudioAmbientUpdate selects the first standing wearer in native player-ID order. */
const PowerupSlot* stopTimeOf(std::span<const PlayerRuntime> players) {
    const PowerupSlot* selected = nullptr;
    s32 firstPlayer = PartyHud::kPlayerCount;
    for (const auto& player : players) {
        if (player.departed || player.life != PlayerLife::Standing || player.actor.player() < 0 ||
            player.actor.player() >= firstPlayer) {
            continue;
        }
        if (const auto* slot = player.actor.save().progress().inventory.powerup(
                powerup::kSpecial, powerup::kStopTime)) {
            selected = slot;
            firstPlayer = player.actor.player();
        }
    }
    return selected;
}

} // namespace
void PartyHud::load(const std::filesystem::path& root, const StringTable* strings) {
    clear();
    m_strings.load(root / kStringsFile);
    if (strings != nullptr) {
        m_strings.translate(*strings, kHelpTextPrefix);
    }
    m_sim.help.setTexts(&m_strings);
}
void PartyHud::clear() {
    m_localBinding = std::make_shared<const u8>(0);
    for (PowerupSelector& selector : m_sim.selectors) {
        selector.close();
    }
    m_sim.relicTicks = 0;
    m_sim.help.clear();
    m_sim.helpPosition.reset();
    m_sim.pickups.clear();
    m_hourglass.clear();
    m_sim.localStopTimeTotal = 0;
    m_sharedStopTimeTotal = nullptr;
}

bool PartyHud::bindHourglass(RenderDevice& device, ItemArchive& archive, f32* sharedTotal) {
    m_localBinding = std::make_shared<const u8>(0);
    m_sharedStopTimeTotal = sharedTotal;
    return m_hourglass.bind(device, archive);
}

void PartyHud::stepHourglass(f32 seconds, std::span<const PlayerRuntime> players) {
    m_hourglass.step(seconds);
    // A scenario or carried save can begin with the item already present. Ordinary pickups
    // record the total in focusPickup; toggling or pausing must not refill the sand.
    if (stopTimeTotal() == 0) {
        if (const auto* slot = stopTimeOf(players)) {
            stopTimeTotal() = slot->strength;
        }
    }
}

std::optional<ChallengeHud::Look>
PartyHud::hourglassLook(std::span<const PlayerRuntime> players) const {
    const auto* slot = stopTimeOf(players);
    if (slot == nullptr) {
        return std::nullopt;
    }
    // The shared timer uses a signed ratio: two permanent (-1) durations are full,
    // whereas a permanent wearer with another player's finite total is over-empty.
    const f32 ratio = stopTimeTotal() != 0 ? slot->strength / stopTimeTotal() : 0;
    return m_hourglass.look(ratio, 1, true);
}
bool PartyHud::postHelp(s32 id, usize index, std::span<PlayerRuntime> players,
                        LevelSoundscape& audio, s32 number, std::optional<Vec3> position) {
    if (index >= players.size()) {
        return false;
    }
    std::vector<HelpReader> readers;
    for (PlayerRuntime& player : players) {
        if (player.life == PlayerLife::Standing) {
            readers.push_back(HelpReader{player.actor.player(), &player.actor.save().helpSeen,
                                         &player.helpHeard});
        }
    }
    const CharacterSave& namedSave = players[index].actor.save();
    const HelpSpeaker speaker{namedSave.character, PickupVoices::carriesPojo(namedSave)};
    const HelpMessageSpec* spec = m_sim.help.post(id, position ? -1 : players[index].actor.player(),
                                                  readers, number, speaker);
    if (spec == nullptr) {
        return false;
    }
    m_sim.helpPosition = position;
    {
        // A turbo attack's name is called from the character's own class's bank; the
        // narrator's lines are in either of its banks. Both wait in the narrator's queue, and
        // an announcement that would wait too long is dropped whole (fn_8009CB44).
        const auto lead = HelpMessages::voiceLead(id, readers.size() > 1);
        const bool named = lead != HelpMessages::VoiceLead::None && !spec->classVoice &&
                           !spec->commonVoice && players[index].figure != nullptr;
        const f32 wait = HelpMessages::voiceWait(id, named ? lead : HelpMessages::VoiceLead::None);
        if (spec->commonVoice) {
            audio.playNamed(spec->voice);
        } else if (!audio.narrationRoom(wait)) {
            return true; // shown, but not heard
        } else if (spec->classVoice && index < players.size() && players[index].figure != nullptr) {
            audio.queueNarrationFrom(players[index].figure->voice(), spec->voice,
                                     players[index].actor.player());
        } else if (named) {
            const CharacterSave& save = players[index].actor.save();
            const std::array has{std::string_view{"S_HAS"}, spec->voice};
            const std::span<const std::string_view> lines =
                lead == HelpMessages::VoiceLead::PlayerHas ? std::span{has}
                                                           : std::span{has}.subspan(1);
            // Becoming Pojo is announced under the character's own name; the original's
            // "POJO IS NOW POJO" named the new form twice.
            const bool asPojo = PickupVoices::carriesPojo(save) && id != HelpMessages::kNowPojo;
            audio.announce(players[index].figure->voice(),
                           PickupVoices::nameOf(save.character, save.color), asPojo, lines, wait,
                           AnnouncementSubject{save.character, save.color, asPojo,
                                               players[index].actor.player()});
        } else {
            const CharacterSave& save = players[index].actor.save();
            audio.queueNarration(
                spec->voice, LevelSoundscape::Narrator::Either,
                AnnouncementSubject{save.character, save.color, PickupVoices::carriesPojo(save)});
        }
    }
    return true;
}

bool PartyHud::postLines(std::vector<std::string> lines, s32 player) {
    if (!m_sim.help.postLines(std::move(lines), player)) {
        return false;
    }
    m_sim.helpPosition.reset();
    return true;
}

void PartyHud::stepSelector(PlayerActor& actor, const SelectorInput& input, s32 ticks,
                            LevelSoundscape& audio, bool challenge) {
    const auto slot = static_cast<usize>(std::clamp(actor.player(), 0, kPlayerCount - 1));
    switch (
        m_sim.selectors[slot].step(input, actor.save().progress().inventory, ticks, challenge)) {
    case SelectorCue::Opened:
    case SelectorCue::Closed: audio.playNamed(kMenuMoveSound); break;
    case SelectorCue::Moved: audio.playNamed(kSelectorMoveSound); break;
    case SelectorCue::Switched: audio.playNamed(kMenuSelectSound); break;
    case SelectorCue::None: break;
    }
}

void PartyHud::focusPickup(const PlayerActor& actor, s32 kind, u32 flags) {
    if (actor.player() < 0 || actor.player() >= kPlayerCount) {
        return;
    }
    const Inventory& inventory = actor.save().progress().inventory;
    m_sim.selectors[static_cast<usize>(actor.player())].focus(inventory, kind, flags);
    if (kind == powerup::kSpecial && (flags & powerup::kStopTime) != 0) {
        // PlayerAddPowerup resets one shared sand total to the post-pickup duration, including
        // a duplicate's half-strength extension. This is independent of which wearer is shown.
        for (const auto& slot : inventory.powerups) {
            if (slot.held() && slot.kind == kind && (slot.flags & powerup::kStopTime) != 0) {
                stopTimeTotal() = slot.strength;
                break;
            }
        }
    }
}

StatusBoxView PartyHud::status(s32 player, std::span<const PlayerRuntime> players,
                               const PowerupSelector* selector) {
    StatusBoxView view;
    const auto found = std::ranges::find_if(players, [player](const PlayerRuntime& runtime) {
        return runtime.actor.player() == player;
    });
    if (found == players.end() || found->departed) {
        return view;
    }
    const PlayerActor* actor = &found->actor;
    const CharacterSave& save = actor->save();
    view.mode = StatusBoxView::Mode::Status;
    view.active = true;
    view.classIndex = save.character;
    view.color = save.color;
    view.name = save.name;
    view.level = experienceLevel(save.experience());
    view.gold = save.gold;
    if (found->life != PlayerLife::Standing) {
        view.inTower = found->life == PlayerLife::InTower;
        view.towerPrompt = view.inTower && found->towerPrompt;
        view.health = 0;
        return view;
    }
    view.health = save.health();
    view.turbo = found->turbo.look();
    view.keys = save.progress().inventory.keys;
    view.potions = static_cast<s32>(save.progress().inventory.potions.size());
    view.potionKind = save.progress().inventory.nextPotion();
    view.runes = save.progress().relics.runes;
    view.bossKeys = save.progress().relics.shards;
    const Inventory& inventory = save.progress().inventory;
    const s32 usage = selector != nullptr ? selector->usageSlot(inventory)
                                          : PowerupSelector{}.usageSlot(inventory);
    if (usage >= 0) {
        view.powerup = inventory.powerups[static_cast<usize>(usage)];
    }
    return view;
}

std::optional<Vec3> PartyHud::helpAnchor(std::span<const PlayerRuntime> players) const {
    for (const auto& runtime : players) {
        if (runtime.actor.player() == m_sim.help.player()) {
            return runtime.actor.attentionPoint();
        }
    }
    return m_sim.helpPosition;
}
void PartyHud::saveLocal(LocalSnapshot& saved) const {
    saved.m_state = m_sim;
    saved.m_owner = this;
    saved.m_binding = m_localBinding;
    m_hourglass.saveLocal(saved.m_hourglass);
    saved.m_sharedTotal = m_sharedStopTimeTotal;
    saved.m_total = stopTimeTotal();
}

bool PartyHud::canRestoreLocal(const LocalSnapshot& saved) const {
    return saved.m_owner == this && saved.m_binding.lock() == m_localBinding &&
           saved.m_sharedTotal == m_sharedStopTimeTotal &&
           m_hourglass.canRestoreLocal(saved.m_hourglass);
}

bool PartyHud::restoreLocal(const LocalSnapshot& saved) {
    if (!canRestoreLocal(saved)) {
        return false;
    }
    m_sim = saved.m_state;
    m_hourglass.restoreLocal(saved.m_hourglass);
    stopTimeTotal() = saved.m_total;
    return true;
}

bool PartyHud::appendDigest(NativeStateDigest& digest, const LocalSnapshot* saved) const {
    digest.string("party-hud-native-v1");
    digest.fields<6>(saved ? saved->m_state : m_sim);
    digest.flag(m_sharedStopTimeTotal != nullptr);
    digest.real(saved ? saved->m_total : stopTimeTotal());
    // The message table only lends help its words: the lines help shows are visited with its
    // admission state above.
    if (saved) {
        m_hourglass.appendLocalDigest(digest, saved->m_hourglass);
    } else {
        m_hourglass.appendNativeDigest(digest);
    }
    return digest.good();
}

bool PartyHud::appendNativeDigest(NativeStateDigest& digest) const {
    return appendDigest(digest, nullptr);
}

bool PartyHud::appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& saved) const {
    if (!canRestoreLocal(saved)) {
        digest.invalidate();
        return false;
    }
    return appendDigest(digest, &saved);
}

} // namespace gdl::game
