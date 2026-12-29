#include <algorithm>
#include <array>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::HostilePackage;
using test::HostilePackageBuilder;
using test::HostilePackageRecord;

namespace {

constexpr usize kManifestBytes = 145;
constexpr usize kPictureBytes = 23;

constexpr std::array<u8, 215> kStableListing{
    0x47, 0x44, 0x4c, 0x50, 0x41, 0x43, 0x4b, 0x00, 0x01, 0x00, 0x02, 0x00, 0x1f, 0x00, 0x00, 0x00,
    0x0a, 0x61, 0x64, 0x64, 0x6f, 0x6e, 0x2e, 0x6a, 0x73, 0x6f, 0x6e, 0x91, 0x00, 0x00, 0x00, 0x0b,
    0x6c, 0x6f, 0x63, 0x61, 0x6c, 0x2f, 0x61, 0x2e, 0x71, 0x6f, 0x69, 0x17, 0x00, 0x00, 0x00, 0x7b,
    0x22, 0x66, 0x6f, 0x72, 0x6d, 0x61, 0x74, 0x22, 0x3a, 0x31, 0x2c, 0x22, 0x69, 0x64, 0x22, 0x3a,
    0x22, 0x61, 0x62, 0x63, 0x22, 0x2c, 0x22, 0x76, 0x65, 0x72, 0x73, 0x69, 0x6f, 0x6e, 0x22, 0x3a,
    0x5b, 0x30, 0x2c, 0x30, 0x2c, 0x30, 0x5d, 0x2c, 0x22, 0x61, 0x70, 0x69, 0x22, 0x3a, 0x31, 0x2c,
    0x22, 0x74, 0x69, 0x74, 0x6c, 0x65, 0x22, 0x3a, 0x22, 0x41, 0x22, 0x2c, 0x22, 0x75, 0x73, 0x65,
    0x73, 0x22, 0x3a, 0x5b, 0x5d, 0x2c, 0x22, 0x70, 0x72, 0x6f, 0x76, 0x69, 0x64, 0x65, 0x73, 0x22,
    0x3a, 0x5b, 0x7b, 0x22, 0x6b, 0x69, 0x6e, 0x64, 0x22, 0x3a, 0x22, 0x74, 0x69, 0x74, 0x6c, 0x65,
    0x2d, 0x62, 0x61, 0x63, 0x6b, 0x64, 0x72, 0x6f, 0x70, 0x22, 0x2c, 0x22, 0x6e, 0x61, 0x6d, 0x65,
    0x22, 0x3a, 0x22, 0x61, 0x22, 0x2c, 0x22, 0x70, 0x69, 0x63, 0x74, 0x75, 0x72, 0x65, 0x22, 0x3a,
    0x22, 0x6c, 0x6f, 0x63, 0x61, 0x6c, 0x2f, 0x61, 0x2e, 0x71, 0x6f, 0x69, 0x22, 0x7d, 0x5d, 0x7d,
    0x71, 0x6f, 0x69, 0x66, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x04, 0x00, 0xc0, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01};

std::vector<u8> stableListing() {
    return {kStableListing.begin(), kStableListing.end()};
}

std::vector<u8> stableListingWith(usize offset, std::span<const u8> field) {
    std::vector<u8> bytes = stableListing();
    std::ranges::copy(field, std::span<u8>(bytes).subspan(offset, field.size()).begin());
    return bytes;
}

std::vector<u8> spliced(std::string_view before, std::span<const u8> between,
                        std::string_view after) {
    std::vector<u8> bytes(before.begin(), before.end());
    bytes.insert(bytes.end(), between.begin(), between.end());
    bytes.insert(bytes.end(), after.begin(), after.end());
    return bytes;
}

std::vector<usize> places(const HostilePackageRecord& record) {
    return {record.nameLengthOffset, record.nameOffset, record.sizeOffset, record.bodyOffset,
            record.bodyBytes};
}

} // namespace

TEST_CASE("the builder writes the example package byte for byte", "[addons][package]") {
    const HostilePackage package = HostilePackageBuilder::stableExample().build();
    CHECK(package.bytes == stableListing());
}

TEST_CASE("the draft example is the same package with one key more", "[addons][package]") {
    constexpr std::string_view kDraftKey = R"("draft":1,)";
    constexpr usize kManifestSizeOffset = 0x1b;
    constexpr usize kAfterApiKey = 0x60;
    std::vector<u8> expected = stableListing();
    expected.at(kManifestSizeOffset) = static_cast<u8>(kManifestBytes + kDraftKey.size());
    expected.insert(expected.begin() + kAfterApiKey, kDraftKey.begin(), kDraftKey.end());

    const HostilePackage package = HostilePackageBuilder::draftExample().build();
    CHECK(package.bytes.size() == 225);
    CHECK(package.bytes == expected);
}

TEST_CASE("the builder tells where it wrote each field", "[addons][package]") {
    const std::array<u8, 3> slack{1, 2, 3};
    const HostilePackage package =
        HostilePackageBuilder::stableExample().slackAfterRecords(slack).build();

    CHECK(package.magicOffset == 0);
    CHECK(package.formatOffset == 0x08);
    CHECK(package.partCountOffset == 0x0a);
    CHECK(package.indexBytesOffset == 0x0c);
    REQUIRE(package.records.size() == 2);
    CHECK(places(package.records.at(0)) ==
          std::vector<usize>{0x10, 0x11, 0x1b, 0x2f + slack.size(), kManifestBytes});
    CHECK(places(package.records.at(1)) ==
          std::vector<usize>{0x1f, 0x20, 0x2b, 0xc0 + slack.size(), kPictureBytes});
    CHECK(package.slackOffset == 0x2f);
    CHECK(package.trailingOffset == kStableListing.size() + slack.size());
}

TEST_CASE("a false value changes its own field and nothing else", "[addons][package]") {
    HostilePackageBuilder builder = HostilePackageBuilder::stableExample();

    SECTION("the magic") {
        const std::array<u8, 8> kZip{'P', 'K', 3, 4, 0xff, 0x80, 0, 1};
        CHECK(builder.magic(kZip).build().bytes == stableListingWith(0x00, kZip));
    }
    SECTION("the format number") {
        CHECK(builder.format(0x0302).build().bytes ==
              stableListingWith(0x08, std::array<u8, 2>{0x02, 0x03}));
    }
    SECTION("the format number with its high byte first") {
        CHECK(builder.bigEndianFormat(1).build().bytes ==
              stableListingWith(0x08, std::array<u8, 2>{0x00, 0x01}));
    }
    SECTION("the part count") {
        CHECK(builder.claimPartCount(257).build().bytes ==
              stableListingWith(0x0a, std::array<u8, 2>{0x01, 0x01}));
        CHECK(builder.claimPartCount(0).build().bytes ==
              stableListingWith(0x0a, std::array<u8, 2>{0x00, 0x00}));
    }
    SECTION("the length of the index") {
        CHECK(builder.claimIndexBytes(0x04030201).build().bytes ==
              stableListingWith(0x0c, std::array<u8, 4>{0x01, 0x02, 0x03, 0x04}));
        CHECK(builder.claimIndexBytes(0).build().bytes ==
              stableListingWith(0x0c, std::array<u8, 4>{}));
    }
    SECTION("the length of a name") {
        CHECK(builder.claimNameLength(1, 65).build().bytes ==
              stableListingWith(0x1f, std::array<u8, 1>{65}));
        CHECK(builder.claimNameLength(1, 0).build().bytes ==
              stableListingWith(0x1f, std::array<u8, 1>{0}));
    }
    SECTION("the size of a part") {
        CHECK(builder.claimSize(0, 0xfffefdfc).build().bytes ==
              stableListingWith(0x1b, std::array<u8, 4>{0xfc, 0xfd, 0xfe, 0xff}));
        CHECK(builder.claimSize(0, 0).build().bytes ==
              stableListingWith(0x1b, std::array<u8, 4>{}));
    }
}

TEST_CASE("a false value moves no place that the builder tells", "[addons][package]") {
    const HostilePackage package = HostilePackageBuilder::stableExample()
                                       .claimPartCount(9)
                                       .claimIndexBytes(9)
                                       .claimNameLength(0, 9)
                                       .claimSize(0, 9)
                                       .build();
    CHECK(places(package.records.at(0)) ==
          std::vector<usize>{0x10, 0x11, 0x1b, 0x2f, kManifestBytes});
    CHECK(places(package.records.at(1)) ==
          std::vector<usize>{0x1f, 0x20, 0x2b, 0xc0, kPictureBytes});
    CHECK(package.trailingOffset == kStableListing.size());
}

TEST_CASE("a magic of another length moves every place after it", "[addons][package]") {
    const HostilePackage package =
        HostilePackageBuilder::stableExample().magic(std::array<u8, 2>{'P', 'K'}).build();
    CHECK(package.bytes.size() == kStableListing.size() - 6);
    CHECK(package.formatOffset == 2);
    CHECK(package.partCountOffset == 4);
    CHECK(package.indexBytesOffset == 6);
    CHECK(places(package.records.at(0)) ==
          std::vector<usize>{0x0a, 0x0b, 0x15, 0x29, kManifestBytes});
}

TEST_CASE("records keep the order and the names they were given", "[addons][package]") {
    constexpr std::string_view kNameWithNul("b\0\xff", 3);
    const HostilePackage package = HostilePackageBuilder()
                                       .part(kNameWithNul, "one")
                                       .part("a", "")
                                       .part("a", "two")
                                       .part("", "x")
                                       .build();
    constexpr std::array<u8, 41> kExpected{
        'G', 'D', 'L', 'P', 'A', 'C', 'K', 0, 1, 0, 4,   0, 25, 0, 0, 0, 3, 'b', 0, 0xff, 3,
        0,   0,   0,   1,   'a', 0,   0,   0, 0, 1, 'a', 3, 0,  0, 0, 0, 1, 0,   0, 0};
    std::vector<u8> expected(kExpected.begin(), kExpected.end());
    for (const char letter : std::string_view("onetwox")) {
        expected.push_back(static_cast<u8>(letter));
    }
    CHECK(package.bytes == expected);
}

TEST_CASE("a package without a part is a header alone", "[addons][package]") {
    constexpr std::array<u8, 16> kExpected{'G', 'D', 'L', 'P', 'A', 'C', 'K', 0,
                                           1,   0,   0,   0,   0,   0,   0,   0};
    CHECK(std::ranges::equal(HostilePackageBuilder().build().bytes, kExpected));
}

TEST_CASE("bytes after the last record belong to the index", "[addons][package]") {
    const std::array<u8, 3> slack{0xaa, 0xbb, 0xcc};
    std::vector<u8> expected = stableListingWith(0x0c, std::array<u8, 1>{0x1f + 3});
    expected.insert(expected.begin() + 0x2f, slack.begin(), slack.end());
    CHECK(HostilePackageBuilder::stableExample().slackAfterRecords(slack).build().bytes ==
          expected);
}

TEST_CASE("bytes after the last body are counted nowhere", "[addons][package]") {
    const std::array<u8, 3> trailing{0xaa, 0xbb, 0xcc};
    std::vector<u8> expected = stableListing();
    expected.insert(expected.end(), trailing.begin(), trailing.end());
    const HostilePackage package =
        HostilePackageBuilder::stableExample().trailingAfterBodies(trailing).build();
    CHECK(package.bytes == expected);
    CHECK(package.trailingOffset == kStableListing.size());
}

TEST_CASE("a package can be cut at every offset", "[addons][package]") {
    const std::span<const u8> whole(kStableListing);
    for (usize offset = 0; offset <= whole.size(); ++offset) {
        CAPTURE(offset);
        const HostilePackage package = HostilePackageBuilder::stableExample().cutAt(offset).build();
        CHECK(std::ranges::equal(package.bytes, whole.first(offset)));
        CHECK(package.trailingOffset == whole.size());
    }
    CHECK_THROWS_AS(HostilePackageBuilder::stableExample().cutAt(whole.size() + 1).build(),
                    std::out_of_range);
}

TEST_CASE("a value that does not fit its field is cut to the field's width", "[addons][package]") {
    const std::string name(0x0141, 'n');
    const HostilePackage package = HostilePackageBuilder().part(name, "body").build();
    const HostilePackageRecord& record = package.records.at(0);
    CHECK(package.bytes.at(record.nameLengthOffset) == 0x41);
    CHECK(record.sizeOffset == record.nameOffset + name.size());
    CHECK(record.bodyOffset == record.sizeOffset + sizeof(u32));
    CHECK(package.bytes.size() == record.bodyOffset + 4);
}

TEST_CASE("a false value needs a record that is there", "[addons][package]") {
    HostilePackageBuilder builder = HostilePackageBuilder::stableExample();
    CHECK_THROWS_AS(builder.claimNameLength(2, 1), std::out_of_range);
    CHECK_THROWS_AS(builder.claimSize(2, 1), std::out_of_range);
    HostilePackage package = builder.build();
    CHECK_THROWS_AS(package.replaceBody(2, {}), std::out_of_range);
    CHECK(package.bytes == stableListing());
}

TEST_CASE("a replaced body leaves the index as it was until the sizes are corrected",
          "[addons][package]") {
    constexpr std::string_view kBefore = "{\"first\":1}";
    constexpr std::string_view kAfter = "the last one";
    constexpr std::string_view kTrailing = "end";
    const std::vector<u8> trailing(kTrailing.begin(), kTrailing.end());
    const auto packageWith = [&](std::span<const u8> middle) {
        return HostilePackageBuilder()
            .part("addon.json", kBefore)
            .part("shared/b.json", middle)
            .part("shared/c.json", kAfter)
            .trailingAfterBodies(trailing)
            .build();
    };
    const std::vector<u8> old{1, 2, 3, 4, 5};
    HostilePackage package = packageWith(old);
    const std::vector<u8> index(package.bytes.begin(),
                                package.bytes.begin() +
                                    static_cast<std::ptrdiff_t>(package.slackOffset));

    std::vector<u8> replacement;
    SECTION("by a longer one") {
        replacement.assign(300, 0xee);
    }
    SECTION("by a shorter one") {
        replacement.assign(2, 0xee);
    }
    SECTION("by nothing") {}

    package.replaceBody(1, replacement);
    CHECK(std::ranges::equal(std::span<const u8>(package.bytes).first(index.size()), index));
    CHECK(std::ranges::equal(std::span<const u8>(package.bytes).subspan(index.size()),
                             spliced(kBefore, replacement, "the last oneend")));

    package.correctIndexSizes();
    const HostilePackage expected = packageWith(replacement);
    CHECK(package.bytes == expected.bytes);
    CHECK(package.trailingOffset == expected.trailingOffset);
    for (usize record = 0; record < expected.records.size(); ++record) {
        CAPTURE(record);
        CHECK(places(package.records.at(record)) == places(expected.records.at(record)));
    }
}

TEST_CASE("a body can be replaced by another one of the same package", "[addons][package]") {
    HostilePackage package = HostilePackageBuilder::stableExample().build();
    const HostilePackageRecord manifest = package.records.at(0);
    const std::vector<u8> before = package.bytes;
    const auto text = std::span<const u8>(before).subspan(manifest.bodyOffset, manifest.bodyBytes);

    package.replaceBody(
        1, std::span<const u8>(package.bytes).subspan(manifest.bodyOffset, manifest.bodyBytes));
    CHECK(std::ranges::equal(
        std::span<const u8>(package.bytes).subspan(package.records.at(1).bodyOffset), text));
}

TEST_CASE("the corrected sizes replace false ones and mend no other field", "[addons][package]") {
    HostilePackage package = HostilePackageBuilder::stableExample()
                                 .claimPartCount(7)
                                 .claimNameLength(1, 9)
                                 .claimSize(0, 1)
                                 .claimSize(1, 0xffffffff)
                                 .build();
    package.correctIndexSizes();
    CHECK(package.bytes == HostilePackageBuilder::stableExample()
                               .claimPartCount(7)
                               .claimNameLength(1, 9)
                               .build()
                               .bytes);
}

TEST_CASE("a body or a size that was cut away cannot be changed", "[addons][package]") {
    HostilePackage package = HostilePackageBuilder::stableExample().cutAt(0x2c).build();
    CHECK_THROWS_AS(package.replaceBody(0, {}), std::out_of_range);
    CHECK_THROWS_AS(package.correctIndexSizes(), std::out_of_range);
}
