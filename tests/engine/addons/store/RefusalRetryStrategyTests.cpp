#include <array>
#include <chrono>
#include <optional>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/core/Types.h"
#include "engine/platform/DurableFileAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using namespace std::chrono_literals;

namespace {

#ifdef _WIN32
constexpr std::array<u32, 3> kPassing{5, 32, 33};
constexpr std::array<u32, 6> kFinal{2, 3, 19, 112, 123, 183};
#else
constexpr std::array<u32, 3> kPassing{EACCES, EPERM, EWOULDBLOCK};
constexpr std::array<u32, 6> kFinal{ENOENT, ENOTDIR, EROFS, ENOSPC, EIO, EINVAL};
#endif

constexpr u32 kPausesInTheWindow = 40;
constexpr u32 kEndlessTries = 1'000;

FileChange refused(u32 number) {
    return {.outcome = FileChangeOutcome::Refused, .refusal = SystemRefusal{.number = number}};
}

class RefusedAct {
public:
    RefusedAct(test::StoreClockProxy& clock, u32 refusals, u32 number)
        : m_clock(clock), m_refusals(refusals), m_number(number) {}

    FileChange perform() {
        m_starts.push_back(m_clock.elapsed());
        REQUIRE(m_starts.size() < kEndlessTries);
        m_clock.advance(m_length);
        return m_starts.size() <= m_refusals ? refused(m_number) : FileChange{};
    }

    void setLength(std::chrono::milliseconds length) { m_length = length; }
    usize tries() const noexcept { return m_starts.size(); }
    const std::vector<std::chrono::milliseconds>& starts() const noexcept { return m_starts; }

private:
    test::StoreClockProxy& m_clock;
    u32 m_refusals;
    u32 m_number;
    std::chrono::milliseconds m_length{0};
    std::vector<std::chrono::milliseconds> m_starts;
};

FileChange patiently(test::StoreClockProxy& clock, RefusedAct& act) {
    return RefusalRetryStrategy(clock, RefusalPatience::TriesAgain).run([&] {
        return act.perform();
    });
}

} // namespace

TEST_CASE("an act that is refused forty times and then not has been done", "[addons][store]") {
    for (const u32 number : kPassing) {
        CAPTURE(number);
        test::StoreClockProxy clock;
        RefusedAct act(clock, kPausesInTheWindow, number);
        CHECK(patiently(clock, act) == FileChange{});
        CHECK(act.tries() == 41);
        CHECK(clock.elapsed() == 8s);
        CHECK(clock.pauses() == std::vector<std::chrono::milliseconds>(kPausesInTheWindow, 200ms));
    }
}

TEST_CASE("the forty-first refusal ends the act with the system's number", "[addons][store]") {
    for (const u32 number : kPassing) {
        CAPTURE(number);
        test::StoreClockProxy clock;
        RefusedAct act(clock, kPausesInTheWindow + 1, number);
        CHECK(patiently(clock, act) == refused(number));
        CHECK(act.tries() == 41);
        CHECK(clock.elapsed() == 8s);
    }
}

TEST_CASE("the last refusal is told and not the first", "[addons][store]") {
    test::StoreClockProxy clock;
    std::vector<u32> numbers{kPassing[0], kPassing[1], kFinal[0]};
    usize tries = 0;
    const FileChange answer = RefusalRetryStrategy(clock, RefusalPatience::TriesAgain).run([&] {
        return refused(numbers.at(tries++));
    });
    CHECK(answer == refused(kFinal[0]));
    CHECK(tries == 3);
    CHECK(clock.elapsed() == 400ms);
}

TEST_CASE("a refusal that no waiting can end is final at once", "[addons][store]") {
    for (const u32 number : kFinal) {
        CAPTURE(number);
        test::StoreClockProxy clock;
        RefusedAct act(clock, 1, number);
        CHECK(patiently(clock, act) == refused(number));
        CHECK(act.tries() == 1);
        CHECK(clock.pauses().empty());
    }
}

TEST_CASE("an answer that is no refusal is never asked for again", "[addons][store]") {
    for (const FileChangeOutcome outcome :
         {FileChangeOutcome::Done, FileChangeOutcome::NameTaken, FileChangeOutcome::NothingThere}) {
        test::StoreClockProxy clock;
        u32 tries = 0;
        const FileChange told{.outcome = outcome, .refusal = std::nullopt};
        CHECK(RefusalRetryStrategy(clock, RefusalPatience::TriesAgain).run([&] {
            ++tries;
            return told;
        }) == told);
        CHECK(tries == 1);
        CHECK(clock.pauses().empty());
    }
}

TEST_CASE("the window is counted from before the first try and takes in the acts themselves",
          "[addons][store]") {
    test::StoreClockProxy clock;
    RefusedAct slow(clock, kEndlessTries, kPassing[1]);
    slow.setLength(3s);
    CHECK(patiently(clock, slow) == refused(kPassing[1]));
    CHECK(slow.starts() == std::vector<std::chrono::milliseconds>{0ms, 3'200ms, 6'400ms});

    test::StoreClockProxy another;
    RefusedAct slowest(another, kEndlessTries, kPassing[1]);
    slowest.setLength(8s);
    CHECK(patiently(another, slowest) == refused(kPassing[1]));
    CHECK(slowest.tries() == 1);
}

TEST_CASE("a second act has a window of its own", "[addons][store]") {
    test::StoreClockProxy clock;
    const RefusalRetryStrategy strategy(clock, RefusalPatience::TriesAgain);
    for (u32 round = 0; round < 2; ++round) {
        RefusedAct act(clock, kEndlessTries, kPassing[0]);
        CHECK(strategy.run([&] { return act.perform(); }) == refused(kPassing[0]));
        CHECK(act.tries() == 41);
    }
}

TEST_CASE("a stop ends the waiting with the refusal that was last", "[addons][store]") {
    test::StoreClockProxy clock;
    clock.meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        if (elapsed == 600ms) {
            clock.stop();
        }
    });
    RefusedAct act(clock, kEndlessTries, kPassing[0]);
    CHECK(patiently(clock, act) == refused(kPassing[0]));
    CHECK(act.tries() == 3);
}

TEST_CASE("only Windows tries a refused act again", "[addons][store]") {
    test::StoreClockProxy clock;
    RefusedAct impatient(clock, 1, kPassing[0]);
    CHECK(RefusalRetryStrategy(clock, RefusalPatience::FinalAtOnce).run([&] {
        return impatient.perform();
    }) == refused(kPassing[0]));
    CHECK(impatient.tries() == 1);
    CHECK(clock.pauses().empty());

    RefusedAct ofTheSystem(clock, 1, kPassing[0]);
    const FileChange answer =
        RefusalRetryStrategy(clock).run([&] { return ofTheSystem.perform(); });
#ifdef _WIN32
    CHECK(answer.isDone());
    CHECK(ofTheSystem.tries() == 2);
#else
    CHECK(answer == refused(kPassing[0]));
    CHECK(ofTheSystem.tries() == 1);
#endif
}

TEST_CASE("the refusal of an opening and of a creation is found where they keep it",
          "[addons][store]") {
    test::HostileFolderBuilder scratch("retry-answers");
    scratch.file("there.bin", "there");
    test::StoreClockProxy clock;
    const RefusalRetryStrategy strategy(clock, RefusalPatience::TriesAgain);

    u32 openings = 0;
    const SharedFileOpening opening = strategy.run([&] {
        ++openings;
        return openings == 1
                   ? SharedFileOpening{.found = {.presence = FilePresence::Unreadable,
                                                 .length = 0,
                                                 .refusal = SystemRefusal{.number = kPassing[0]}},
                                       .file = std::nullopt}
                   : SharedFileReadAdapter::open(scratch.path() / "there.bin");
    });
    CHECK(openings == 2);
    REQUIRE(opening.file.has_value());
    CHECK(opening.file->length() == 5);

    u32 creations = 0;
    const DurableFileCreation creation = strategy.run([&] {
        ++creations;
        return creations == 1
                   ? DurableFileCreation{.change = refused(kPassing[0]), .file = std::nullopt}
                   : DurableFileAdapter::create(scratch.path() / "made.bin");
    });
    CHECK(creations == 2);
    CHECK(creation.change.isDone());
    CHECK(creation.file.has_value());
}

TEST_CASE("the refusal of a listing is found where it keeps it", "[addons][store]") {
    test::HostileFolderBuilder scratch("retry-listing");
    scratch.file("there.bin", "there");
    test::StoreClockProxy clock;
    u32 listings = 0;
    const FolderLook listing = RefusalRetryStrategy(clock, RefusalPatience::TriesAgain).run([&] {
        ++listings;
        return listings == 1
                   ? FolderLook{.folder = {.presence = FilePresence::Unreadable,
                                           .length = 0,
                                           .refusal = SystemRefusal{.number = kPassing[0]}},
                                .names = {}}
                   : FilePresenceAdapter::list(scratch.path());
    });
    CHECK(listings == 2);
    REQUIRE(listing.isComplete());
    CHECK(listing.names.size() == 1);
}
