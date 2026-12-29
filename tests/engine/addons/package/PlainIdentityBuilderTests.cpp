#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::HostilePackageBuilder;
using test::PlainIdentity;
using test::PlainIdentityBuilder;

namespace {

constexpr std::string_view kFullChunk =
    "5fce37f3129150ce7ec3939b54016d9c1fd01364e27b0a788dc634064aec76b1";
constexpr std::string_view kZeroByteChunk =
    "6e340b9cffb37a989ca544e6bb780a2c78901d3fb33738768511a30617afa01d";
constexpr std::string_view kChunkLessOneByte =
    "2a25c93431609f3aa02a017b64c8876dfc4cc3f7c0e21614c20a8d0667b1ce4c";

struct KnownPattern {
    usize bytes = 0;
    std::string_view id;
    std::vector<std::string_view> chunkHashes;
};

std::vector<u8> pattern(usize count) {
    std::vector<u8> bytes;
    bytes.reserve(count);
    for (usize place = 0; place < count; ++place) {
        bytes.push_back(static_cast<u8>((7 * place) + (place >> 8U)));
    }
    return bytes;
}

std::vector<std::string> hexTexts(const PlainIdentity& identity) {
    std::vector<std::string> texts;
    texts.reserve(identity.chunkHashes.size());
    for (const std::array<u8, 32>& hash : identity.chunkHashes) {
        texts.push_back(PlainIdentityBuilder::hexText(hash));
    }
    return texts;
}

} // namespace

TEST_CASE("the example package has its known id", "[addons][package]") {
    const std::vector<u8> bytes = HostilePackageBuilder::stableExample().build().bytes;
    REQUIRE(bytes.size() == 215);
    const PlainIdentity identity = PlainIdentityBuilder(bytes).build();
    CHECK(hexTexts(identity) ==
          std::vector<std::string>{
              "a99d20695e74642bd025c46a0779643584c90b95d59631117d8f72ab6062f707"});
    CHECK(PlainIdentityBuilder::hexText(identity.id) ==
          "86917591a797a0ae9cf71fe581ea698d6522e5aea7482152d6a81afec7552535");
}

TEST_CASE("the draft example has its known id", "[addons][package]") {
    const std::vector<u8> bytes = HostilePackageBuilder::draftExample().build().bytes;
    REQUIRE(bytes.size() == 225);
    const PlainIdentity identity = PlainIdentityBuilder(bytes).build();
    CHECK(hexTexts(identity) ==
          std::vector<std::string>{
              "dccea5f22a77c8f90aba806c0173b2c55fb5c99691bae8adbe824098ce24e1cd"});
    CHECK(PlainIdentityBuilder::hexText(identity.id) ==
          "df55a1bd6a57a8c35a77029909fb78121afedf3a001386c1c9942d5d2c934a36");
}

TEST_CASE("the plain formula hashes each chunk of 65,536 bytes for itself", "[addons][package]") {
    const std::vector<KnownPattern> known{
        {.bytes = 0,
         .id = "efa818e9c6c2b92a5b33f5740cb4e091b6d4b0e32ae17d51cce7f5bdfa76662d",
         .chunkHashes = {}},
        {.bytes = 65'535,
         .id = "a096080eb23fd6c419013ba0c10c06a743e6ac913ef0ff5b64c18146fc03be01",
         .chunkHashes = {kChunkLessOneByte}},
        {.bytes = 65'536,
         .id = "a8b8913ff613fe62ab575c54c1b4b388d7bb224c404141b07222afd45f457d10",
         .chunkHashes = {kFullChunk}},
        {.bytes = 65'537,
         .id = "335bbbdd28ce72d2ec3b531408f478adcf82943b4873b5d686fad0b58bed4971",
         .chunkHashes = {kFullChunk, kZeroByteChunk}},
        {.bytes = 131'072,
         .id = "9198a408e3a214babc10c55d94c111e6039a5c7d1d667267234dbee44f232e1c",
         .chunkHashes = {kFullChunk, kFullChunk}},
        {.bytes = 131'073,
         .id = "561a8514886a044c681d5321ba2c0782e317cac14b864f7894695c11d4669d98",
         .chunkHashes = {kFullChunk, kFullChunk, kZeroByteChunk}}};
    for (const KnownPattern& row : known) {
        CAPTURE(row.bytes);
        const std::vector<u8> bytes = pattern(row.bytes);
        const PlainIdentity identity = PlainIdentityBuilder(bytes).build();
        CHECK(PlainIdentityBuilder::hexText(identity.id) == row.id);
        CHECK(hexTexts(identity) ==
              std::vector<std::string>(row.chunkHashes.begin(), row.chunkHashes.end()));
    }
}

TEST_CASE("a hash is written as 64 digits in lower case", "[addons][package]") {
    std::array<u8, 32> hash{};
    hash.front() = 0x0a;
    hash.back() = 0xf0;
    CHECK(PlainIdentityBuilder::hexText(hash) == "0a" + std::string(60, '0') + "f0");
}
