#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltStagesFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/package/PartIndexBuilder.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/packing/PackageImageBuilder.h"
#include "engine/core/Types.h"

#include "SyntheticBytes.h"
#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::BuiltStagesFacade;
using test::HostilePackageBuilder;
using test::SyntheticBytes;

namespace {

using Bytes = std::vector<u8>;

struct NamedBody {
    std::string name;
    Bytes body;
};

struct Built {
    std::optional<PackageRefusal> refusal;
    Bytes image;
};

Bytes bytesOf(std::string_view text) {
    return SyntheticBytes().putText(text).bytes();
}

std::vector<PackageImagePart> viewsOf(std::span<const NamedBody> parts) {
    std::vector<PackageImagePart> views;
    for (const NamedBody& part : parts) {
        views.push_back({.name = part.name, .body = part.body});
    }
    return views;
}

Built builtFrom(std::span<const NamedBody> parts,
                u64 mostFileBytes = PackageLimits::kMostImportedBytes) {
    Built built;
    built.refusal = PackageImageBuilder(mostFileBytes).build(viewsOf(parts), built.image);
    return built;
}

Bytes writtenInOrder(std::span<const NamedBody> parts) {
    HostilePackageBuilder builder;
    for (const NamedBody& part : parts) {
        builder.part(part.name, part.body);
    }
    return builder.build().bytes;
}

std::vector<NamedBody> partsReadFrom(std::span<const u8> image) {
    PackageMemoryAdapter source(image);
    PackageWindowIterator windows(source, image.size(), std::nullopt);
    REQUIRE_FALSE(windows.toFirst().has_value());
    PackageHeader header;
    REQUIRE_FALSE(PackageHeaderBuilder(image.size(), image.size())
                      .build(windows.window(), header)
                      .has_value());
    PackagePartTable table;
    REQUIRE_FALSE(
        PartIndexBuilder(image.size(), header).build(windows.window(), table).has_value());
    std::vector<NamedBody> parts;
    for (const PackagePart& part : table.parts) {
        const std::span<const u8> body = image.subspan(part.place, part.bytes);
        parts.push_back({.name = part.name, .body = Bytes(body.begin(), body.end())});
    }
    return parts;
}

std::vector<NamedBody> orderedExample() {
    return {
        {.name = "addon.json", .body = bytesOf("{}")},
        {.name = "local/b.json", .body = bytesOf("[1]")},
        {.name = "shared/a-b.json", .body = bytesOf("[2,2]")},
        {.name = "shared/a.json", .body = bytesOf("[3]")},
        {.name = "shared/a.json/b.json", .body = bytesOf("[4,4,4]")},
        {.name = "shared/a_b.json", .body = Bytes(70'000, u8{'5'})},
    };
}

std::vector<NamedBody> withPart(std::string_view name, std::string_view body = "[]") {
    return {{.name = "addon.json", .body = bytesOf("{}")},
            {.name = std::string(name), .body = bytesOf(body)}};
}

std::string numberedName(usize number) {
    std::string name = "shared/" + std::to_string(1'000 + number);
    name.append(PackageLimits::kLongestPartName - name.size() - 2, 'a');
    return name + ".b";
}

std::vector<NamedBody> numberedParts(usize count) {
    std::vector<NamedBody> parts{{.name = "addon.json", .body = bytesOf("{}")}};
    while (parts.size() < count) {
        parts.push_back({.name = numberedName(parts.size()), .body = bytesOf("[]")});
    }
    return parts;
}

RefusalValue integer(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

std::optional<PackageRefusal> tooLarge(s64 size, s64 limit) {
    return PackageRefusal{.code = AddonCode::FileTooLarge,
                          .stage = IntakeStage::S1,
                          .values = {integer(size), integer(limit)}};
}

} // namespace

TEST_CASE("the image of the smallest package is the known 175 bytes", "[addons][package]") {
    constexpr std::string_view kManifest =
        R"({"format":1,"id":"abc","version":[0,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
        R"("provides":[{"kind":"room-preset","name":"a","auto-aim":true}]})";
    const std::array<NamedBody, 1> parts{
        NamedBody{.name = "addon.json", .body = bytesOf(kManifest)}};
    const Bytes expected = SyntheticBytes()
                               .putText("GDLPACK")
                               .putU8(0)
                               .putBytes(std::array<u8, 8>{1, 0, 1, 0, 15, 0, 0, 0})
                               .putU8(10)
                               .putText("addon.json")
                               .putBytes(std::array<u8, 4>{0x90, 0, 0, 0})
                               .putText(kManifest)
                               .bytes();
    const Built built = builtFrom(parts);
    CHECK_FALSE(built.refusal.has_value());
    CHECK(built.image == expected);
    CHECK(built.image.size() == 175);
    CHECK(test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(built.image).build().id) ==
          "0c057a6f34fbac0cf799ffa46b682130839ae123eff16759a22604cc887fe29e");
}

TEST_CASE("every order of the same parts gives the same image", "[addons][package]") {
    std::vector<NamedBody> parts = orderedExample();
    const Bytes expected = writtenInOrder(parts);
    usize orders = 0;
    usize sameImages = 0;
    do {
        const Built built = builtFrom(parts);
        ++orders;
        sameImages += !built.refusal.has_value() && built.image == expected ? 1U : 0U;
    } while (std::ranges::next_permutation(parts, {}, &NamedBody::name).found);
    CHECK(orders == 720);
    CHECK(sameImages == orders);
}

TEST_CASE("the parts read from an image give the same image again", "[addons][package]") {
    const Built first = builtFrom(orderedExample());
    REQUIRE_FALSE(first.refusal.has_value());
    std::vector<NamedBody> parts = partsReadFrom(first.image);
    REQUIRE(parts.size() == 6);
    std::ranges::reverse(parts);
    const Built second = builtFrom(parts);
    CHECK_FALSE(second.refusal.has_value());
    CHECK(second.image == first.image);
}

TEST_CASE("an image holds 256 parts with the longest names and no part more", "[addons][package]") {
    const std::vector<NamedBody> most = numberedParts(256);
    const Built built = builtFrom(most);
    CHECK_FALSE(built.refusal.has_value());
    CHECK(built.image.size() == 16 + 17'610 + 512);
    CHECK(built.image == writtenInOrder(most));

    CHECK(builtFrom(numberedParts(257)).refusal == PackageRefusal{.code = AddonCode::ContainerCount,
                                                                  .stage = IntakeStage::S1,
                                                                  .place = 10,
                                                                  .values = {integer(257)}});
}

TEST_CASE("parts that no package may hold are refused as the reader would refuse their package",
          "[addons][package]") {
    using enum AddonCode;
    struct Refused {
        std::vector<NamedBody> parts;
        AddonCode code;
    };
    const std::string longestName = "shared/" + std::string(52, 'a') + ".json";
    REQUIRE(longestName.size() == PackageLimits::kLongestPartName);
    const std::vector<Refused> cases{
        {.parts = {}, .code = ContainerTruncated},
        {.parts = {{.name = "shared/stages.json", .body = bytesOf("[]")}}, .code = IndexFirst},
        {.parts = {{.name = "", .body = bytesOf("[]")},
                   {.name = "addon.json", .body = bytesOf("{}")}},
         .code = IndexNameLength},
        {.parts = withPart("shared/a" + longestName.substr(7)), .code = IndexNameLength},
        {.parts = withPart("shared/Stages.json"), .code = NameAlphabet},
        {.parts = withPart("shared/../stages.json"), .code = NameSegment},
        {.parts = withPart("extra/stages.json"), .code = NameRoot},
        {.parts = withPart("addon.json"), .code = NameRoot},
        {.parts = withPart("shared/stages"), .code = NameSuffix},
        {.parts = withPart("shared/stages.json", ""), .code = IndexEmptyPart},
        {.parts = {{.name = "addon.json", .body = bytesOf("{}")},
                   {.name = "shared/stages.json", .body = bytesOf("[1]")},
                   {.name = "shared/stages.json", .body = bytesOf("[2]")}},
         .code = IndexDuplicate},
        {.parts = {{.name = "addon.json", .body = Bytes(32'769, u8{' '})}},
         .code = ManifestTooLarge},
    };
    for (const Refused& refused : cases) {
        CAPTURE(refused.parts.size(), static_cast<int>(refused.code));
        Bytes image{1, 2, 3};
        const std::optional<PackageRefusal> refusal =
            PackageImageBuilder(PackageLimits::kMostImportedBytes)
                .build(viewsOf(refused.parts), image);
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == refused.code);
        CHECK(refusal == BuiltStagesFacade::refusalOf(writtenInOrder(refused.parts),
                                                      PackageLimits::kMostImportedBytes));
        CHECK(image == Bytes{1, 2, 3});
    }
    CHECK_FALSE(builtFrom(withPart(longestName)).refusal.has_value());
    const std::array<NamedBody, 1> largestManifest{
        NamedBody{.name = "addon.json", .body = Bytes(32'768, u8{' '})}};
    CHECK_FALSE(builtFrom(largestManifest).refusal.has_value());
}

TEST_CASE("a name or a count that its field cannot hold is refused and never written short",
          "[addons][package]") {
    const std::string name = "shared/" + std::string(250, 'a');
    REQUIRE(name.size() == 257);
    CHECK(builtFrom(withPart(name)).refusal ==
          PackageRefusal{.code = AddonCode::IndexNameLength,
                         .stage = IntakeStage::S2,
                         .place = 31,
                         .values = {integer(1), integer(255)}});

    const Bytes body = bytesOf("{}");
    const std::vector<PackageImagePart> parts(65'537, {.name = "addon.json", .body = body});
    Bytes image;
    CHECK(PackageImageBuilder(PackageLimits::kMostImportedBytes).build(parts, image) ==
          PackageRefusal{.code = AddonCode::ContainerCount,
                         .stage = IntakeStage::S1,
                         .place = 10,
                         .values = {integer(65'535)}});
    CHECK(image.empty());
}

TEST_CASE("an image reaches the caller's limit and is refused one byte above it",
          "[addons][package]") {
    const std::vector<NamedBody> parts = withPart("shared/stages.json", "[1,2,3]");
    const Built built = builtFrom(parts, 63);
    CHECK_FALSE(built.refusal.has_value());
    CHECK(built.image.size() == 63);
    CHECK(builtFrom(parts, 62).refusal == tooLarge(63, 62));
}

TEST_CASE("parts too large for a package are refused before memory is asked for their image",
          "[addons][package]") {
    const std::vector<NamedBody> names = numberedParts(256);
    const Bytes body(1'048'576);
    std::vector<PackageImagePart> parts = viewsOf(names);
    for (PackageImagePart& part : parts) {
        part.body = body;
    }
    Bytes image;
    std::optional<PackageRefusal> refusal;
    test::AllocationLedgerObserver ledger;
    refusal = PackageImageBuilder(PackageLimits::kMostImportedBytes).build(parts, image);
    const test::AllocationAccount account = ledger.finish();
    CHECK(refusal == tooLarge(268'435'456 + 16 + 17'610, 268'435'456));
    CHECK(account.totalRequested < 262'144);
}
