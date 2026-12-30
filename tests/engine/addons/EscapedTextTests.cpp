#include <string>
#include <string_view>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"

using namespace gdl;

namespace {

template <typename Path>
concept NamesAFinding = requires(const Path& path) { Finding{.path = path}; };

template <typename Path>
concept StartsAListOfFindings = requires(const Path& path) { FindingListBuilder(path); };

static_assert(NamesAFinding<EscapedText>);
static_assert(!NamesAFinding<std::string>);
static_assert(!NamesAFinding<std::string_view>);
static_assert(!NamesAFinding<const char*>);

static_assert(StartsAListOfFindings<EscapedText>);
static_assert(!StartsAListOfFindings<std::string>);
static_assert(!StartsAListOfFindings<std::string_view>);
static_assert(!StartsAListOfFindings<const char*>);

static_assert(!std::is_default_constructible_v<EscapedText>);
static_assert(!std::is_constructible_v<EscapedText, std::string>);
static_assert(!std::is_constructible_v<EscapedText, std::string_view>);
static_assert(!std::is_constructible_v<EscapedText, const char*>);
static_assert(!std::is_assignable_v<EscapedText&, std::string>);

} // namespace

TEST_CASE("escaped text gives the text that was made of a name", "[addons][names]") {
    CHECK(FileNameTextAdapter::fromBytes("my walk").text() == "my%20walk");
    CHECK(EscapedText::ofNoFile().text() == "-");
}

TEST_CASE("two escaped texts are the same when they are spelled the same", "[addons][names]") {
    const EscapedText walk = FileNameTextAdapter::fromBytes("my walk");
    CHECK(walk == FileNameTextAdapter::fromUtf16(u"my walk"));
    CHECK(walk != FileNameTextAdapter::fromBytes("my%20walk"));
    CHECK(walk != EscapedText::ofNoFile());
}
