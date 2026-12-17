#pragma once

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/audio/SoundClip.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"

#include "game/shop/ShopLook.h"
#include "game/shop/ShopSounds.h"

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
    std::array<bool, 4> moving{}; ///< the seats whose rows the looks say still move
    s32 visitsBegun = 0;
};

/** A look that fills its marker over the screen, lays out one Continue control per lane and,
 * while a lane shops, a Buy and a Sell control on its cursor's row whatever that row holds,
 * throws on the frame told to, trades sideways when told to, and says the rows of the seats its
 * record names still move. */
class FakeShopLook final : public game::ShopLook {
public:
    static constexpr Color kMarker = Color::rgba(12, 200, 34, 255);
    static constexpr Rect kContinue{4, 4, 40, 10};
    static constexpr Rect kBuy{4, 20, 40, 10};   ///< in a shopping lane's area
    static constexpr Rect kSell{50, 20, 40, 10}; ///< in a shopping lane's area

    FakeShopLook(std::string id, FakeShopRecord& record, const u32& idleWaits, s32 throwsOnDraw,
                 bool sideways = false)
        : m_id(std::move(id)), m_record(record), m_idleWaits(idleWaits),
          m_throwsOnDraw(throwsOnDraw), m_sideways(sideways) {}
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
            if (lane.phase == game::ShopPhase::Shopping) {
                frame.controls.add(
                    Rect{area.x + kBuy.x, kBuy.y, kBuy.width, kBuy.height},
                    {lane.member.player, lane.phase, game::ShopPointerAction::Buy, lane.cursor},
                    area);
                frame.controls.add(
                    Rect{area.x + kSell.x, kSell.y, kSell.width, kSell.height},
                    {lane.member.player, lane.phase, game::ShopPointerAction::Sell, lane.cursor},
                    area);
            }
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
    bool tradesSideways() const noexcept override { return m_sideways; }
    bool rowsMoving(s32 seat) const noexcept override {
        return seat >= 0 && seat < static_cast<s32>(m_record.moving.size()) &&
               m_record.moving[static_cast<usize>(seat)];
    }
    void beginVisit() override { ++m_record.visitsBegun; }

private:
    std::string m_id;
    FakeShopRecord& m_record;
    const u32& m_idleWaits;
    s32 m_throwsOnDraw;
    bool m_sideways;
};

/** How a fake look's game answers one kind of sound: Dark Legacy's, silence, or its own. */
enum class FakeSoundAnswer : u8 { DarkLegacy, Silence, Own };

/** What a test's look sounds were asked and did, kept apart from them so that it outlives each. */
struct FakeShopSoundsRecord {
    static constexpr std::string_view kBank = "FAKE"; ///< the bank its own sounds name

    std::vector<std::string> worldGames; ///< the world game of each opened
    std::vector<game::ShopVisit> visits; ///< the visit of each opened
    std::vector<std::string> levelNames;
    std::vector<usize> partySizes;
    s32 visitEnds = 0;
    s32 musicAsks = 0;
    s32 tallyAsks = 0;
    std::vector<game::ShopEvent> cues;
    std::vector<SoundHandle> linesAfter; ///< what each level line was to wait on
    std::vector<bool> updates;           ///< `heard` at each update
    std::vector<SoundHandle> given;      ///< handles handed to the screen
    SoundHandle kept = kNoSound;         ///< a loop of its own, never handed over
    s32 stops = 0;
    s32 freed = 0;
    s32 givenPlayingAtStop = 0; ///< handles handed over still playing as it was stopped
    s32 playingAtFree = 0;      ///< any of its sounds still playing as it was freed
};

/** Sounds of a look's own game that answer each kind as told, playing a clip of their own, and
 * that start a loop of their own at their first update. */
class FakeShopSounds final : public game::ShopSounds {
public:
    struct Answers {
        FakeSoundAnswer music = FakeSoundAnswer::Own;
        FakeSoundAnswer cues = FakeSoundAnswer::Own;
        FakeSoundAnswer lines = FakeSoundAnswer::Own;
        FakeSoundAnswer tally = FakeSoundAnswer::Own;
        bool keepsWorldMusic = false;
        std::vector<FakeSoundAnswer> eachLine; ///< the nth level line's answer, `lines` past them
    };

    FakeShopSounds(FakeShopSoundsRecord& record, Answers answers)
        : m_record(record), m_answers(std::move(answers)) {
        constexpr u32 kRate = 8000;
        m_clip.sampleRate = kRate;
        m_clip.channels = 1;
        m_clip.samples.assign(kRate / 4, 0.25f);
        m_shot.steps.push_back(SoundSequenceStep{&m_clip, false, false});
        m_shot.bank = FakeShopSoundsRecord::kBank;
        m_loop.steps.push_back(SoundSequenceStep{&m_clip, true, true});
        m_loop.bank = FakeShopSoundsRecord::kBank;
    }
    ~FakeShopSounds() override {
        ++m_record.freed;
        if (m_output != nullptr) {
            m_record.playingAtFree = static_cast<s32>(std::ranges::count_if(
                m_record.given, [&](SoundHandle h) { return m_output->isPlaying(h); }));
            m_record.playingAtFree += m_output->isPlaying(m_record.kept) ? 1 : 0;
        }
    }
    FakeShopSounds(const FakeShopSounds&) = delete;
    FakeShopSounds& operator=(const FakeShopSounds&) = delete;

    std::optional<SoundHandle> startMusic(SoundPlayer& output) override {
        ++m_record.musicAsks;
        return answer(output, m_answers.music, m_loop, SoundCategory::Music);
    }
    bool keepsWorldMusic() const override { return m_answers.keepsWorldMusic; }
    std::optional<SoundHandle> playCue(SoundPlayer& output, const game::ShopEvent& event) override {
        m_record.cues.push_back(event);
        return answer(output, m_answers.cues, m_shot, SoundCategory::Effects);
    }
    std::optional<SoundHandle> levelGained(SoundPlayer& output, const game::PartyMember& /*member*/,
                                           SoundHandle after) override {
        const usize line = m_record.linesAfter.size();
        m_record.linesAfter.push_back(after);
        const FakeSoundAnswer how =
            line < m_answers.eachLine.size() ? m_answers.eachLine[line] : m_answers.lines;
        if (how != FakeSoundAnswer::Own) {
            return answer(output, how, m_shot, SoundCategory::Effects);
        }
        m_output = &output;
        const SoundHandle handle = output.playAfter(after, m_shot);
        m_record.given.push_back(handle);
        return handle;
    }
    std::optional<SoundHandle> startTallyLoop(SoundPlayer& output) override {
        ++m_record.tallyAsks;
        return answer(output, m_answers.tally, m_loop, SoundCategory::Effects);
    }
    void update(SoundPlayer& output, const game::ShopSession& /*session*/, bool heard) override {
        m_record.updates.push_back(heard);
        if (m_record.kept == kNoSound) {
            m_output = &output;
            m_record.kept = output.play(m_loop);
        }
    }
    void stop(SoundPlayer& output) override {
        ++m_record.stops;
        m_record.givenPlayingAtStop = static_cast<s32>(std::ranges::count_if(
            m_record.given, [&](SoundHandle h) { return output.isPlaying(h); }));
        output.stop(m_record.kept);
    }
    void endVisit(SoundPlayer& output) override {
        ++m_record.visitEnds;
        output.stop(m_record.kept);
        m_record.kept = kNoSound;
    }

private:
    std::optional<SoundHandle> answer(SoundPlayer& output, FakeSoundAnswer how,
                                      const SoundSequence& sequence, SoundCategory category) {
        switch (how) {
        case FakeSoundAnswer::DarkLegacy: return std::nullopt;
        case FakeSoundAnswer::Silence: return kNoSound;
        case FakeSoundAnswer::Own: break;
        }
        m_output = &output;
        const SoundHandle handle = output.play(sequence, 1, category);
        m_record.given.push_back(handle);
        return handle;
    }

    FakeShopSoundsRecord& m_record;
    Answers m_answers;
    SoundClip m_clip;
    SoundSequence m_shot;
    SoundSequence m_loop;
    SoundPlayer* m_output = nullptr;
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
        return std::make_unique<FakeShopLook>(std::string(id), record, m_idleWaits, throwsOnDraw,
                                              sideways);
    }
    std::unique_ptr<game::ShopSounds> openSounds(std::string_view /*id*/,
                                                 const game::ShopSoundsSetup& setup) override {
        if (!withSounds) {
            return nullptr;
        }
        sounds.worldGames.emplace_back(setup.worldGame);
        sounds.visits.push_back(setup.visit);
        sounds.levelNames.emplace_back(setup.levelName);
        sounds.partySizes.push_back(setup.party.size());
        return std::make_unique<FakeShopSounds>(sounds, answers);
    }

    std::vector<game::ShopStyleOffer> offered;
    std::vector<std::string> opened;
    FakeShopRecord record;
    usize partySize = 0;
    s32 asks = 0;
    s32 throwsOnDraw = 0;  ///< the frame a look opened from now throws on; 0 for never
    bool sideways = false; ///< whether a look opened from now trades with right and left
    bool failing = false;
    bool withSounds = false; ///< whether a look opened has sounds of its own game
    FakeShopSounds::Answers answers;
    FakeShopSoundsRecord sounds;

private:
    const u32& m_idleWaits;
    std::vector<game::ShopStyleOffer> m_built;
};

} // namespace gdl::test
