#include <algorithm>
#include <chrono>
#include <optional>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoredPackageSourceAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "game/addons/GameIntakeFacade.h"

using namespace gdl;
using namespace std::chrono_literals;

namespace {

using Bytes = std::vector<u8>;
using Places = std::vector<u64>;

#ifdef _WIN32
constexpr SystemRefusal kHeld{.number = 32};
constexpr SystemRefusal kBroken{.number = 23};
#else
constexpr SystemRefusal kHeld{.number = EACCES};
constexpr SystemRefusal kBroken{.number = EIO};
#endif

constexpr usize kEndless = 1'000;

struct ScriptedFile {
    Bytes bytes;
    u64 lengthAtTheOpening = 0;
    SystemRefusal refusal = kHeld;
    usize refusals = 0;
    Places places;

    explicit ScriptedFile(Bytes content)
        : bytes(std::move(content)), lengthAtTheOpening(bytes.size()) {}
};

class ScriptedFileProxy final : public ReadableStoreFile {
public:
    explicit ScriptedFileProxy(ScriptedFile& file) noexcept : m_file(file) {}

    u64 length() const override { return m_file.lengthAtTheOpening; }

    FileReading readAt(u64 offset, std::span<u8> window) const override {
        m_file.places.push_back(offset);
        if (m_file.refusals > 0) {
            --m_file.refusals;
            return {.outcome = FileReadOutcome::Refused, .refusal = m_file.refusal};
        }
        const std::span<const u8> left =
            std::span<const u8>(m_file.bytes).subspan(std::min<usize>(offset, m_file.bytes.size()));
        const std::span<const u8> given = left.first(std::min(window.size(), left.size()));
        std::ranges::copy(given, window.begin());
        const bool isCutShort =
            given.size() < window.size() && m_file.bytes.size() < m_file.lengthAtTheOpening;
        return {.outcome = isCutShort ? FileReadOutcome::CutShort : FileReadOutcome::Whole,
                .bytes = given.size(),
                .refusal = std::nullopt};
    }

private:
    ScriptedFile& m_file;
};

class ReadSample {
public:
    explicit ReadSample(Bytes content = {1, 2, 3, 4, 5})
        : m_file(std::move(content)), m_opened(m_file),
          m_source(m_opened, RefusalRetryStrategy(m_clock, RefusalPatience::TriesAgain),
                   m_stop.get_token()) {}

    ScriptedFile& file() { return m_file; }
    test::StoreClockProxy& clock() { return m_clock; }
    std::stop_source& stop() { return m_stop; }
    StoredPackageSourceAdapter& source() { return m_source; }

private:
    ScriptedFile m_file;
    ScriptedFileProxy m_opened;
    test::StoreClockProxy m_clock;
    std::stop_source m_stop;
    StoredPackageSourceAdapter m_source;
};

SourceByteCount refusedWith(SystemRefusal refusal) {
    return {.bytes = 0, .systemError = static_cast<s32>(refusal.number)};
}

IntakeResult takenIn(PackageSource& source) {
    game::GameIntakeFacade game("1.2.0");
    return PackageIntakeFacade::read(
        {.source = source, .depth = IntakeDepth::Full, .tables = game.tables()});
}

} // namespace

TEST_CASE("a stored package is read window after window from its open file", "[addons][store]") {
    ReadSample sample;
    CHECK(sample.source().fileBytes() == SourceByteCount{.bytes = 5});

    Bytes window(3);
    CHECK(sample.source().read(window) == SourceByteCount{.bytes = 3});
    CHECK(window == Bytes{1, 2, 3});
    CHECK(sample.source().read(window) == SourceByteCount{.bytes = 2});
    CHECK(window == Bytes{4, 5, 3});
    CHECK(sample.source().read(window) == SourceByteCount{.bytes = 0});
    CHECK(sample.file().places == Places{0, 3, 5});
}

TEST_CASE("intake accepts a sound package through its open file", "[addons][store]") {
    ReadSample sample(test::SamplePackage::of("lantern").bytes);
    const IntakeResult result = takenIn(sample.source());
    CHECK(result.accepted.has_value());
    CHECK_FALSE(result.refusal.has_value());
}

TEST_CASE("a read that another program holds up goes on at the same place", "[addons][store]") {
    ReadSample sample;
    Bytes window(3);
    REQUIRE(sample.source().read(window).bytes == 3);
    sample.file().refusals = 3;

    CHECK(sample.source().read(window) == SourceByteCount{.bytes = 2});
    CHECK(window == Bytes{4, 5, 3});
    CHECK(sample.file().places == Places{0, 3, 3, 3, 3});
    CHECK(sample.clock().pauses() == std::vector<std::chrono::milliseconds>(3, 200ms));
}

TEST_CASE("a read that stays refused gives the number of the system", "[addons][store]") {
    ReadSample held;
    held.file().refusals = kEndless;
    Bytes window(3);
    CHECK(held.source().read(window) == refusedWith(kHeld));
    CHECK(held.clock().elapsed() == 8s);

    ReadSample broken;
    broken.file().refusals = 1;
    broken.file().refusal = kBroken;
    CHECK(broken.source().read(window) == refusedWith(kBroken));
    CHECK(broken.clock().pauses().empty());
}

TEST_CASE("a file that lost its end after the opening is a changed file for intake",
          "[addons][store]") {
    ReadSample sample(test::SamplePackage::of("lantern").bytes);
    sample.file().bytes.pop_back();
    const IntakeResult result = takenIn(sample.source());
    REQUIRE(result.refusal.has_value());
    CHECK(result.refusal.value().code == AddonCode::FileChanged);
}

TEST_CASE("after a request to stop neither the length nor a byte is given", "[addons][store]") {
    ReadSample sample;
    Bytes window(3);
    REQUIRE(sample.source().read(window).bytes == 3);
    sample.stop().request_stop();

    CHECK(sample.source().fileBytes().systemError.has_value());
    CHECK(sample.source().read(window).systemError.has_value());
    CHECK(sample.file().places == Places{0});
}
