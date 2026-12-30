#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <fstream>
#include <ios>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/PackagePartProxy.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using namespace std::chrono_literals;

namespace {

using Bytes = std::vector<u8>;
using Told = std::vector<AddonCode>;

#ifdef _WIN32
constexpr SystemRefusal kHeld{.number = 32};
constexpr SystemRefusal kBroken{.number = 23};
#else
constexpr SystemRefusal kHeld{.number = EACCES};
constexpr SystemRefusal kBroken{.number = EIO};
#endif

constexpr usize kChunk = PackageLimits::kChunkBytes;
constexpr usize kEndless = 1'000;

constexpr usize kManifest = 0;
constexpr usize kSmall = 1;
constexpr usize kToTheEdge = 2;
constexpr usize kOneChunk = 3;
constexpr usize kAcross = 4;
constexpr usize kLast = 5;

Bytes pattern(usize bytes, u32 seed) {
    Bytes body;
    body.reserve(bytes);
    for (usize place = 0; place < bytes; ++place) {
        seed = seed * 1'664'525U + 1'013'904'223U;
        body.push_back(static_cast<u8>(seed >> 24U));
    }
    return body;
}

struct BuiltPackage {
    Bytes bytes;
    std::vector<Bytes> bodies;
    std::shared_ptr<AcceptedPackage> accepted = std::make_shared<AcceptedPackage>();
};

struct NamedBody {
    std::string name;
    Bytes body;
};

BuiltPackage packageOf(const std::vector<NamedBody>& parts) {
    test::HostilePackageBuilder builder;
    BuiltPackage package;
    for (const NamedBody& part : parts) {
        builder.part(part.name, std::span<const u8>(part.body));
        package.bodies.push_back(part.body);
    }
    const test::HostilePackage built = builder.build();
    package.bytes = built.bytes;
    for (usize index = 0; index < parts.size(); ++index) {
        const test::HostilePackageRecord& record = built.records.at(index);
        package.accepted->parts.parts.push_back({.name = parts.at(index).name,
                                                 .place = record.bodyOffset,
                                                 .bytes = static_cast<u32>(record.bodyBytes)});
    }
    PackageIdentityBuilder identity(package.bytes.size());
    const CheckedBytesProxy image(package.bytes);
    for (usize place = 0; place < image.size(); place += kChunk) {
        identity.takeWindow(image.slice(place, std::min(kChunk, image.size() - place)));
    }
    package.accepted->identity = std::move(identity).build();
    return package;
}

std::vector<NamedBody> partsWithoutTheEdge() {
    return {{.name = "manifest.json", .body = pattern(700, 1)},
            {.name = "shared/small.json", .body = pattern(40, 2)},
            {.name = "shared/edge.json", .body = {0}},
            {.name = "shared/chunk.json", .body = pattern(kChunk, 4)},
            {.name = "shared/across.json", .body = pattern(2 * kChunk + 900, 5)},
            {.name = "shared/last.json", .body = pattern(300, 6)}};
}

BuiltPackage samplePackage() {
    std::vector<NamedBody> parts = partsWithoutTheEdge();
    const u64 edgePlace = packageOf(parts).accepted->parts.parts.at(kToTheEdge).place;
    parts.at(kToTheEdge).body = pattern(kChunk - edgePlace, 3);
    return packageOf(parts);
}

struct ReadCall {
    u64 place = 0;
    usize bytes = 0;

    bool operator==(const ReadCall&) const = default;
};

struct ChangeableFile {
    Bytes bytes;
    std::vector<ReadCall> calls;
    usize refusals = 0;
    SystemRefusal refusal = kHeld;
    bool isCutShort = false;
    std::function<void()> meet;
};

class ChangeableFileProxy final : public ReadableStoreFile {
public:
    explicit ChangeableFileProxy(ChangeableFile& file) noexcept : m_file(file) {}

    u64 length() const override { return m_file.bytes.size(); }

    FileReading readAt(u64 offset, std::span<u8> window) const override {
        if (m_file.meet) {
            m_file.meet();
        } else {
            m_file.calls.push_back({.place = offset, .bytes = window.size()});
        }
        if (m_file.refusals > 0) {
            --m_file.refusals;
            return {.outcome = FileReadOutcome::Refused, .refusal = m_file.refusal};
        }
        const std::span<const u8> left =
            std::span<const u8>(m_file.bytes).subspan(std::min<usize>(offset, m_file.bytes.size()));
        const std::span<const u8> given = left.first(std::min(window.size(), left.size()));
        std::ranges::copy(given, window.begin());
        return {.outcome = m_file.isCutShort ? FileReadOutcome::CutShort : FileReadOutcome::Whole,
                .bytes = given.size(),
                .refusal = std::nullopt};
    }

private:
    ChangeableFile& m_file;
};

class MountedSample {
public:
    explicit MountedSample(BuiltPackage package = samplePackage())
        : m_package(std::move(package)),
          m_reader(std::make_unique<ChangeableFileProxy>(m_file), m_package.accepted,
                   RefusalRetryStrategy(m_clock, RefusalPatience::TriesAgain),
                   [this](AddonCode code) { m_told.push_back(code); }) {
        m_file.bytes = m_package.bytes;
    }

    const Bytes& body(usize part) const { return m_package.bodies.at(part); }
    u64 placeOf(usize part) const { return m_package.accepted->parts.parts.at(part).place; }
    AcceptedPackage& accepted() { return *m_package.accepted; }
    void changeByteAt(u64 place) { m_file.bytes.at(place) ^= 1U; }

    ChangeableFile& file() { return m_file; }
    PackagePartProxy& reader() { return m_reader; }
    test::StoreClockProxy& clock() { return m_clock; }
    const Told& told() const { return m_told; }

private:
    BuiltPackage m_package;
    ChangeableFile m_file;
    test::StoreClockProxy m_clock;
    Told m_told;
    PackagePartProxy m_reader;
};

const Told kToldOnce{AddonCode::PackageChanged};

TEST_CASE("each part is given byte for byte, in any order and more than once", "[addons][store]") {
    MountedSample mounted;
    REQUIRE(mounted.placeOf(kOneChunk) == kChunk);
    REQUIRE(mounted.placeOf(kAcross) == 2 * kChunk);
    REQUIRE(mounted.placeOf(kLast) % kChunk != 0);

    for (const usize part : {kLast, kAcross, kOneChunk, kToTheEdge, kSmall, kManifest, kAcross}) {
        INFO("part " << part);
        CHECK((mounted.reader().readPart(part) == mounted.body(part)));
    }
    CHECK(mounted.told().empty());
}

TEST_CASE("a part is read as the whole chunks that cover it, once and no more", "[addons][store]") {
    MountedSample mounted;
    const usize lastChunk = mounted.file().bytes.size() - 4 * kChunk;
    REQUIRE(lastChunk < kChunk);

    const std::array<ReadCall, 6> expected{
        ReadCall{.place = 0, .bytes = kChunk},
        ReadCall{.place = 0, .bytes = kChunk},
        ReadCall{.place = 0, .bytes = kChunk},
        ReadCall{.place = kChunk, .bytes = kChunk},
        ReadCall{.place = 2 * kChunk, .bytes = 2 * kChunk + lastChunk},
        ReadCall{.place = 4 * kChunk, .bytes = lastChunk}};
    for (usize part = 0; part < expected.size(); ++part) {
        INFO("part " << part);
        mounted.file().calls.clear();
        REQUIRE(mounted.reader().readPart(part).has_value());
        CHECK((mounted.file().calls == std::vector{expected.at(part)}));
    }
}

TEST_CASE("a part that ends with the package at the end of a chunk is read to there",
          "[addons][store]") {
    std::vector<NamedBody> parts = partsWithoutTheEdge();
    parts.resize(kToTheEdge + 1);
    const u64 edgePlace = packageOf(parts).accepted->parts.parts.at(kToTheEdge).place;
    parts.at(kToTheEdge).body = pattern(2 * kChunk - edgePlace, 3);
    MountedSample mounted(packageOf(parts));
    REQUIRE(mounted.file().bytes.size() == 2 * kChunk);

    CHECK((mounted.reader().readPart(kToTheEdge) == mounted.body(kToTheEdge)));
    CHECK((mounted.file().calls == std::vector{ReadCall{.place = 0, .bytes = 2 * kChunk}}));
}

TEST_CASE("one changed byte in a chunk that covers the part gives nothing", "[addons][store]") {
    const MountedSample sample;
    const u64 across = sample.placeOf(kAcross);
    const u64 last = sample.placeOf(kLast);
    const std::array<std::pair<usize, u64>, 7> changes{std::pair{kSmall, sample.placeOf(kSmall)},
                                                       std::pair{kSmall, u64{0}},
                                                       std::pair{kSmall, u64{kChunk - 1}},
                                                       std::pair{kAcross, across},
                                                       std::pair{kAcross, across + kChunk},
                                                       std::pair{kAcross, last - 1},
                                                       std::pair{kAcross, last}};
    for (const auto& [part, place] : changes) {
        INFO("part " << part << ", byte " << place);
        MountedSample mounted;
        mounted.changeByteAt(place);
        CHECK_FALSE(mounted.reader().readPart(part).has_value());
        CHECK((mounted.told() == kToldOnce));
    }
}

TEST_CASE("a change is met by the first part whose chunks hold it and by none before",
          "[addons][store]") {
    MountedSample mounted;
    mounted.changeByteAt(mounted.placeOf(kLast));

    CHECK((mounted.reader().readPart(kSmall) == mounted.body(kSmall)));
    CHECK((mounted.reader().readPart(kOneChunk) == mounted.body(kOneChunk)));
    CHECK(mounted.told().empty());
    CHECK_FALSE(mounted.reader().readPart(kLast).has_value());
    CHECK((mounted.told() == kToldOnce));
}

TEST_CASE("after a change no further part is read, and it is told once", "[addons][store]") {
    MountedSample mounted;
    const std::optional<Bytes> earlier = mounted.reader().readPart(kOneChunk);
    mounted.changeByteAt(mounted.placeOf(kLast));
    REQUIRE_FALSE(mounted.reader().readPart(kLast).has_value());
    mounted.changeByteAt(mounted.placeOf(kLast));
    mounted.file().calls.clear();

    for (const usize part : {kLast, kSmall, kOneChunk}) {
        CHECK_FALSE(mounted.reader().readPart(part).has_value());
    }
    CHECK(mounted.file().calls.empty());
    CHECK((mounted.told() == kToldOnce));
    CHECK((earlier == mounted.body(kOneChunk)));
}

TEST_CASE("a file that lost its end gives nothing of what it lost", "[addons][store]") {
    MountedSample shortened;
    shortened.file().bytes.pop_back();
    CHECK((shortened.reader().readPart(kOneChunk) == shortened.body(kOneChunk)));
    CHECK_FALSE(shortened.reader().readPart(kLast).has_value());
    CHECK((shortened.told() == kToldOnce));

    MountedSample cutShort;
    cutShort.file().isCutShort = true;
    CHECK_FALSE(cutShort.reader().readPart(kOneChunk).has_value());
    CHECK((cutShort.told() == kToldOnce));
}

TEST_CASE("a file that lost a zero at its end is changed like any other", "[addons][store]") {
    std::vector<NamedBody> parts = partsWithoutTheEdge();
    parts.at(kLast).body.back() = 0;
    MountedSample mounted(packageOf(parts));
    mounted.file().bytes.pop_back();

    CHECK_FALSE(mounted.reader().readPart(kLast).has_value());
    CHECK((mounted.told() == kToldOnce));
}

TEST_CASE("bytes behind the package's end are neither read nor taken for a change",
          "[addons][store]") {
    MountedSample mounted;
    mounted.file().bytes.push_back(1);

    CHECK((mounted.reader().readPart(kLast) == mounted.body(kLast)));
    CHECK(mounted.told().empty());
}

TEST_CASE("a read that another program holds up is tried again and changes nothing",
          "[addons][store]") {
    MountedSample mounted;
    mounted.file().refusals = 3;

    CHECK((mounted.reader().readPart(kAcross) == mounted.body(kAcross)));
    CHECK((mounted.clock().pauses() == std::vector<std::chrono::milliseconds>(3, 200ms)));
    CHECK(mounted.told().empty());
}

TEST_CASE("a read that stays refused retires the package", "[addons][store]") {
    MountedSample held;
    held.file().refusals = kEndless;
    CHECK_FALSE(held.reader().readPart(kSmall).has_value());
    CHECK(held.clock().elapsed() == 8s);
    CHECK((held.told() == kToldOnce));

    MountedSample broken;
    broken.file().refusals = 1;
    broken.file().refusal = kBroken;
    CHECK_FALSE(broken.reader().readPart(kSmall).has_value());
    CHECK(broken.clock().pauses().empty());
    CHECK_FALSE(broken.reader().readPart(kSmall).has_value());
    CHECK(broken.file().calls.size() == 1);
    CHECK((broken.told() == kToldOnce));
}

TEST_CASE("a part that the package does not have gives nothing and retires nothing",
          "[addons][store]") {
    MountedSample mounted;
    CHECK_FALSE(mounted.reader().readPart(kLast + 1).has_value());
    CHECK(mounted.file().calls.empty());
    CHECK(mounted.told().empty());
    CHECK((mounted.reader().readPart(kLast) == mounted.body(kLast)));
}

TEST_CASE("a chunk without a hash in the table is never handed on", "[addons][store]") {
    MountedSample mounted;
    mounted.accepted().identity.chunkTable.hashes.pop_back();
    CHECK((mounted.reader().readPart(kOneChunk) == mounted.body(kOneChunk)));
    CHECK_FALSE(mounted.reader().readPart(kLast).has_value());
    CHECK((mounted.told() == kToldOnce));
}

TEST_CASE("two threads that meet a change at once tell it once", "[addons][store]") {
    MountedSample mounted;
    mounted.changeByteAt(mounted.placeOf(kSmall));
    std::barrier<> bothRead(2);
    mounted.file().meet = [&] { bothRead.arrive_and_wait(); };

    std::array<bool, 2> given{true, true};
    {
        const std::jthread other(
            [&] { given.at(0) = mounted.reader().readPart(kSmall).has_value(); });
        given.at(1) = mounted.reader().readPart(kManifest).has_value();
    }
    CHECK((given == std::array<bool, 2>{false, false}));
    CHECK((mounted.told() == kToldOnce));
}

std::string textOf(const Bytes& bytes) {
    return {bytes.begin(), bytes.end()};
}

struct OpenedSample {
    BuiltPackage package = samplePackage();
    test::HostileFolderBuilder scratch;
    std::filesystem::path file;
    PlatformStoreFileSystemAdapter disk;
    test::StoreClockProxy clock;
    Told told;

    explicit OpenedSample(std::string_view name) : scratch(name), file(scratch.path() / "a.gwad") {
        scratch.file("a.gwad", textOf(package.bytes));
    }

    std::unique_ptr<PackagePartProxy> reader() {
        StoreFileOpening opening = disk.open(file);
        REQUIRE(opening.file != nullptr);
        return std::make_unique<PackagePartProxy>(std::move(opening.file), package.accepted,
                                                  RefusalRetryStrategy(clock),
                                                  [this](AddonCode code) { told.push_back(code); });
    }
};

TEST_CASE("the parts of a file on the disk are given, also when its name is gone meanwhile",
          "[addons][store]") {
    OpenedSample sample("package-part-deleted");
    const std::unique_ptr<PackagePartProxy> reader = sample.reader();
    CHECK((reader->readPart(kAcross) == sample.package.bodies.at(kAcross)));

    REQUIRE(sample.disk.remove(sample.file).isDone());
    for (usize part = 0; part < sample.package.bodies.size(); ++part) {
        INFO("part " << part);
        CHECK((reader->readPart(part) == sample.package.bodies.at(part)));
    }
    CHECK(sample.told.empty());
}

#ifndef _WIN32
TEST_CASE("a file that another program changes in place on the disk retires its package",
          "[addons][store]") {
    OpenedSample sample("package-part-changed");
    const std::unique_ptr<PackagePartProxy> reader = sample.reader();
    CHECK((reader->readPart(kSmall) == sample.package.bodies.at(kSmall)));
    {
        const u64 place = sample.package.accepted->parts.parts.at(kLast).place;
        std::fstream writer(sample.file, std::ios::binary | std::ios::in | std::ios::out);
        writer.seekp(static_cast<std::streamoff>(place));
        writer.put(static_cast<char>(sample.package.bytes.at(place) ^ 1U));
        writer.close();
        REQUIRE(writer.good());
    }
    CHECK_FALSE(reader->readPart(kLast).has_value());
    CHECK_FALSE(reader->readPart(kSmall).has_value());
    CHECK((sample.told == kToldOnce));
}
#endif

} // namespace
