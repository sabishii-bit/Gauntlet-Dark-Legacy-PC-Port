#include <algorithm>
#include <array>
#include <functional>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalCorpusFactory.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::HostilePackageBuilder;
using test::RefusalVector;

namespace {

using Bytes = std::vector<u8>;

constexpr u32 kHalfOfAllSizes = 0x8000'0000;
constexpr u32 kGreatestSize = 0xFFFF'FFFF;

HostilePackageBuilder valid() {
    return HostilePackageBuilder::stableExample();
}

HostilePackageBuilder manifestAlone() {
    HostilePackageBuilder builder;
    builder.part("addon.json", "{}");
    return builder;
}

std::function<Bytes()> bytesOf(const HostilePackageBuilder& builder) {
    return [copy = builder] { return copy.build().bytes; };
}

Bytes archive() {
    constexpr std::string_view kEntry = "addon.json";
    Bytes bytes{'P', 'K', 3, 4, 20, 0, 0, 0, 0, 0};
    bytes.resize(26);
    bytes.push_back(static_cast<u8>(kEntry.size()));
    bytes.resize(30);
    bytes.insert(bytes.end(), kEntry.begin(), kEntry.end());
    return bytes;
}

Bytes twoPackages() {
    Bytes bytes = valid().build().bytes;
    const Bytes second = bytes;
    bytes.insert(bytes.end(), second.begin(), second.end());
    return bytes;
}

std::vector<RefusalVector> containerVectors() {
    using enum AddonCode;
    constexpr std::array<u8, 1> kOneByte{0};
    constexpr std::array<u8, 8> kOtherMagic{'G', 'D', 'L', 'P', 'A', 'C', 'K', 1};
    const usize whole = valid().build().bytes.size();
    return {
        {"container/empty", [] { return Bytes{}; }, ContainerTruncated},
        {"container/nine-bytes", bytesOf(valid().cutAt(9)), ContainerTruncated},
        {"container/short-header", bytesOf(valid().cutAt(15)), ContainerTruncated},
        {"container/short-not-package", [] { return Bytes(20, 'x'); }, ContainerMagic},
        {"container/bad-magic", bytesOf(valid().magic(kOtherMagic)), ContainerMagic},
        {"container/zip", archive, ContainerMagic},
        {"container/format-2", bytesOf(valid().format(2)), ContainerFormat},
        RefusalVector{.name = "container/format-2-too-large",
                      .build = bytesOf(valid().format(2)),
                      .code = ContainerFormat,
                      .mostFileBytes = whole - 1},
        {"container/format-big-endian", bytesOf(valid().bigEndianFormat(1)), ContainerFormat},
        {"container/count-0", bytesOf(valid().claimPartCount(0)), ContainerCount},
        {"container/count-257", bytesOf(valid().claimPartCount(257)), ContainerCount},
        {"container/index-size-14", bytesOf(valid().claimIndexBytes(14)), ContainerIndexSize},
        {"container/index-size-17611", bytesOf(valid().claimIndexBytes(17'611)),
         ContainerIndexSize},
        {"container/index-size-max", bytesOf(valid().claimIndexBytes(kGreatestSize)),
         ContainerIndexSize},
        {"container/index-past-end", bytesOf(valid().claimIndexBytes(17'610)), ContainerTruncated},
        {"container/truncated-body", bytesOf(valid().cutAt(whole - 1)), ContainerTruncated},
        {"container/trailing-byte", bytesOf(valid().trailingAfterBodies(kOneByte)),
         ContainerTrailing},
        {"container/two-packages", twoPackages, ContainerTrailing},
        {"container/size-sum-wraps",
         bytesOf(manifestAlone()
                     .part("local/a.qoi", "")
                     .part("local/b.qoi", "")
                     .claimSize(1, kHalfOfAllSizes)
                     .claimSize(2, kHalfOfAllSizes)),
         ContainerTruncated},
        {"container/size-max",
         bytesOf(manifestAlone().part("local/a.qoi", "").claimSize(1, kGreatestSize)),
         ContainerTruncated},
    };
}

std::vector<RefusalVector> indexVectors() {
    using enum AddonCode;
    constexpr std::array<u8, 4> kSlack{};
    const usize wholeIndex = valid().build().slackOffset - PackageLimits::kHeaderBytes;
    const std::string overlong = "local/" + std::string(55, 'a') + ".qoi";
    const std::string largeManifest(32'769, ' ');
    return {
        {"index/name-length-0", bytesOf(manifestAlone().part("", "x")), IndexNameLength},
        {"index/name-length-65", bytesOf(manifestAlone().part(overlong, "x")), IndexNameLength},
        {"index/record-crosses-end",
         bytesOf(valid().claimIndexBytes(static_cast<u32>(wholeIndex - 1))), IndexOverrun},
        {"index/fewer-records", bytesOf(valid().claimPartCount(3)), IndexOverrun},
        {"index/slack", bytesOf(valid().slackAfterRecords(kSlack)), IndexSlack},
        {"index/first-not-manifest",
         bytesOf(HostilePackageBuilder().part("local/a.qoi", "x").part("addon.json", "{}")),
         IndexFirst},
        {"index/manifest-twice", bytesOf(manifestAlone().part("addon.json", "{}")), NameRoot},
        {"index/duplicate",
         bytesOf(manifestAlone().part("local/a.qoi", "x").part("local/a.qoi", "y")),
         IndexDuplicate},
        {"index/unsorted",
         bytesOf(manifestAlone().part("local/b.qoi", "x").part("local/a.qoi", "y")), IndexOrder},
        {"index/empty-part", bytesOf(manifestAlone().part("local/a.qoi", "")), IndexEmptyPart},
        {"index/manifest-32769", bytesOf(HostilePackageBuilder().part("addon.json", largeManifest)),
         ManifestTooLarge},
    };
}

std::vector<std::string> none() {
    return {};
}

void checkEach(const std::vector<RefusalVector>& vectors) {
    const test::RefusalVectorVisitor visitor(
        [](std::span<const u8> bytes, const RefusalVector& vector) {
            return BuiltManifestFacade::answerTo(bytes, vector);
        });
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

} // namespace

std::vector<RefusalVector> test::containerCorpus() {
    std::vector<RefusalVector> corpus = containerVectors();
    std::ranges::move(indexVectors(), std::back_inserter(corpus));
    return corpus;
}

TEST_CASE("the packages that the hostile ones are made from reach the manifest",
          "[addons][package][corpus]") {
    for (const HostilePackageBuilder& sound : {valid(), manifestAlone()}) {
        const std::optional<PackageRefusal> refusal =
            BuiltManifestFacade::intakeOf(sound.build().bytes).refusal;
        REQUIRE(refusal.has_value());
        CHECK(refusal->stage == IntakeStage::S3);
    }
}

TEST_CASE("each hostile container is refused with its code", "[addons][package][corpus]") {
    const std::vector<RefusalVector> vectors = containerVectors();
    CHECK(vectors.size() == 20);
    checkEach(vectors);
}

TEST_CASE("each hostile index is refused with its code", "[addons][package][corpus]") {
    const std::vector<RefusalVector> vectors = indexVectors();
    CHECK(vectors.size() == 11);
    checkEach(vectors);
}
