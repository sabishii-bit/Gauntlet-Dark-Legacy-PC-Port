#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/NearestWordVisitor.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

using Nearest = std::optional<std::string_view>;

Nearest nearestOf(std::string_view word, std::initializer_list<std::string_view> candidates) {
    NearestWordVisitor visitor(word);
    for (const std::string_view candidate : candidates) {
        visitor.visit(candidate);
    }
    return visitor.nearest();
}

} // namespace

TEST_CASE("a word one or two changed bytes away is suggested and one three away is not",
          "[addons][package]") {
    CHECK(nearestOf("lst", {"list"}) == Nearest("list"));
    CHECK(nearestOf("lists", {"list"}) == Nearest("list"));
    CHECK(nearestOf("licence", {"license"}) == Nearest("license"));
    CHECK(nearestOf("stage-lits", {"stage-list"}) == Nearest("stage-list"));
    CHECK(nearestOf("t", {"api"}) == Nearest());
    CHECK(nearestOf("ti", {"title"}) == Nearest());
    CHECK(nearestOf("tit", {"title"}) == Nearest("title"));
    CHECK(nearestOf("xitlx", {"title"}) == Nearest("title"));
    CHECK(nearestOf("xixlx", {"title"}) == Nearest());
    CHECK(nearestOf("", {"id"}) == Nearest("id"));
    CHECK(nearestOf("", {"api"}) == Nearest());
}

TEST_CASE("the nearest word wins, and among equals the first in byte order, however they come",
          "[addons][package]") {
    CHECK(nearestOf("mix", {"axx", "max"}) == Nearest("max"));
    CHECK(nearestOf("mix", {"max", "axx"}) == Nearest("max"));
    CHECK(nearestOf("mix", {"min", "max"}) == Nearest("max"));
    CHECK(nearestOf("mix", {"max", "min"}) == Nearest("max"));
    CHECK(nearestOf("mix", {"mi\xC3", "miz"}) == Nearest("miz"));
    CHECK(nearestOf("mix", {}) == Nearest());
}

TEST_CASE("a word that is a candidate itself needs no suggestion", "[addons][package]") {
    CHECK(nearestOf("min", {"min", "max"}) == Nearest());
    CHECK(nearestOf("min", {"max", "min"}) == Nearest());
}

TEST_CASE("only the first 64 candidates of at most 32 bytes are looked at", "[addons][package]") {
    const std::string longest(32, 'a');
    const std::string tooLong(33, 'a');
    CHECK(nearestOf(tooLong, {longest}) == Nearest(longest));
    CHECK(nearestOf(std::string(34, 'a'), {longest}) == Nearest(longest));
    CHECK(nearestOf(std::string(35, 'a'), {longest}) == Nearest());
    CHECK(nearestOf(longest, {tooLong}) == Nearest());
    CHECK(nearestOf(std::string(255, 'a'), {longest, tooLong}) == Nearest());

    for (const usize others : {usize{63}, usize{64}}) {
        CAPTURE(others);
        NearestWordVisitor visitor("lst");
        for (usize other = 0; other < others; ++other) {
            visitor.visit("palette");
        }
        visitor.visit("list");
        CHECK(visitor.nearest().has_value() == (others == 63));
    }
}

TEST_CASE("looking for the nearest word asks for no memory", "[addons][package]") {
    const std::string word(34, 'a');
    const std::string candidate(32, 'a');
    test::AllocationLedgerObserver ledger;
    NearestWordVisitor visitor(word);
    visitor.visit(candidate);
    const bool found = visitor.nearest().has_value();
    const test::AllocationAccount account = ledger.finish();
    CHECK(found);
    CHECK(account.requests == 0);
}
