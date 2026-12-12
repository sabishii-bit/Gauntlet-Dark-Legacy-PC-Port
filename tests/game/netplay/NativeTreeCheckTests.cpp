#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/io/File.h"

#include "TestSupport.h"
#include "game/netplay/AssetDigest.h"
#include "game/netplay/NativeTreeCheck.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using State = NativeTreeCheck::State;
using Json = nlohmann::json;

constexpr auto kSettleTimeout = std::chrono::seconds(30);

/** A small native tree in a fresh folder. */
std::filesystem::path nativeTree(std::string_view name) {
    const auto root = test::scratchDirectory(name);
    writeTextFile(root / "TEST.WAD", "abc");
    std::filesystem::create_directories(root / "SUB");
    writeTextFile(root / "SUB" / "X.BIN", "xyz");
    return root;
}

/** Hashes as the game does, counting each full hash. */
NativeTreeCheck::Hashing counted(std::atomic<s32>& hashes) {
    return [&hashes](const std::filesystem::path& root, const std::stop_token& stop) {
        ++hashes;
        return nativeTreeDigest(root, stop);
    };
}

/** Waits for the check's worker to finish. */
State settled(NativeTreeCheck& check) {
    const auto deadline = std::chrono::steady_clock::now() + kSettleTimeout;
    auto state = check.poll();
    while (state == State::Pending && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        state = check.poll();
    }
    return state;
}

/** Rewrites one field of the record at `file`. */
void rewrite(const std::filesystem::path& file, const char* field, const std::string& value) {
    auto json = Json::parse(readTextFile(file));
    json[field] = value;
    writeTextFile(file, json.dump());
}

TEST_CASE("the native tree's digest is remembered until one of its files changes",
          "[netplay][native-tree-check]") {
    const auto root = nativeTree("native-tree-check-tree");
    const auto record = test::scratchDirectory("native-tree-check-config") / "native-assets.json";
    std::atomic<s32> first{0};
    NativeTreeCheck check(counted(first));
    CHECK(check.poll() == State::Idle);
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    CHECK(first == 1);
    CHECK(check.digest() == assetDigest(root));
    CHECK(std::filesystem::exists(record));

    // Another run of the game, and another visit in it, take the recorded digest.
    std::atomic<s32> later{0};
    NativeTreeCheck next(counted(later));
    next.start(root, record);
    REQUIRE(settled(next) == State::Ready);
    CHECK(next.digest() == check.digest());
    next.start(root, record);
    REQUIRE(settled(next) == State::Ready);
    CHECK(later == 0);

    writeTextFile(root / "SUB" / "X.BIN", "xyzw");
    next.start(root, record);
    REQUIRE(settled(next) == State::Ready);
    CHECK(later == 1);
    CHECK(next.digest() == assetDigest(root));
    CHECK(next.digest() != check.digest());
}

TEST_CASE("a native asset record for another tree or format, or a damaged one, is replaced",
          "[netplay][native-tree-check]") {
    const auto root = nativeTree("native-tree-check-foreign");
    const auto record = test::scratchDirectory("native-tree-check-foreign-config") / "record.json";
    std::atomic<s32> hashes{0};
    {
        NativeTreeCheck check(counted(hashes));
        check.start(root, record);
        REQUIRE(settled(check) == State::Ready);
    }
    const auto expected = assetDigest(root);
    const auto recheck = [&] {
        NativeTreeCheck check(counted(hashes));
        check.start(root, record);
        REQUIRE(settled(check) == State::Ready);
        CHECK(check.digest() == expected);
    };
    const auto kept = readTextFile(record);
    hashes = 0;
    rewrite(record, "root", "elsewhere");
    recheck();
    CHECK(hashes == 1);
    CHECK(readTextFile(record) == kept);
    rewrite(record, "format", "gdl-native-tree-v0");
    recheck();
    CHECK(hashes == 2);
    rewrite(record, "stamps", "gdl-native-stamps-v0");
    recheck();
    CHECK(hashes == 3);
    rewrite(record, "fingerprint", "not a fingerprint");
    recheck();
    CHECK(hashes == 4);
    writeTextFile(record, "{\"format\":");
    recheck();
    CHECK(hashes == 5);
    CHECK(readTextFile(record) == kept);
    recheck();
    CHECK(hashes == 5);
}

TEST_CASE("one native tree named two ways shares its record", "[netplay][native-tree-check]") {
    const auto root = nativeTree("native-tree-check-spelling");
    const auto record = test::scratchDirectory("native-tree-check-spelling-config") / "record.json";
    std::atomic<s32> hashes{0};
    NativeTreeCheck check(counted(hashes));
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    REQUIRE(hashes == 1);

    NativeTreeCheck detour(counted(hashes));
    detour.start(root / "SUB" / "..", record);
    REQUIRE(settled(detour) == State::Ready);
    CHECK(hashes == 1);

    // A relative name exists only on the drive of the working folder.
    const auto relative = std::filesystem::relative(root);
    if (!relative.empty() && relative.is_relative()) {
        NativeTreeCheck nearby(counted(hashes));
        nearby.start(relative, record);
        REQUIRE(settled(nearby) == State::Ready);
        CHECK(hashes == 1);
        CHECK(nearby.digest() == check.digest());
    }
}

TEST_CASE("a native tree check that fails or is stopped writes nothing",
          "[netplay][native-tree-check]") {
    const auto root = nativeTree("native-tree-check-refused");
    const auto config = test::scratchDirectory("native-tree-check-refused-config");
    const auto record = config / "record.json";

    NativeTreeCheck refused(
        [](const std::filesystem::path&, const std::stop_token&) -> HashedNativeTree {
            throw std::runtime_error("refused");
        });
    refused.start(root, record);
    REQUIRE(settled(refused) == State::Failed);
    CHECK(refused.error() == "refused");
    CHECK(refused.digest().empty());
    CHECK_FALSE(std::filesystem::exists(record));

    NativeTreeCheck empty;
    empty.start(test::scratchDirectory("native-tree-check-empty"), record);
    REQUIRE(settled(empty) == State::Failed);
    CHECK_FALSE(empty.error().empty());
    CHECK_FALSE(std::filesystem::exists(record));

    std::atomic<bool> hashing{false};
    std::atomic<s32> hashes{0};
    NativeTreeCheck stopped([&](const std::filesystem::path& tree, const std::stop_token& stop) {
        ++hashes;
        hashing = true;
        const auto deadline = std::chrono::steady_clock::now() + kSettleTimeout;
        while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return nativeTreeDigest(tree, stop);
    });
    stopped.start(root, record);
    const auto deadline = std::chrono::steady_clock::now() + kSettleTimeout;
    while (!hashing && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(hashing);
    stopped.start(root, record); // a check still running carries on
    CHECK(stopped.poll() == State::Pending);
    stopped.stop();
    CHECK(stopped.poll() == State::Idle);
    CHECK(stopped.digest().empty());
    CHECK(stopped.error().empty());
    CHECK(hashes == 1);
    CHECK(std::filesystem::is_empty(config));
}

TEST_CASE("forgetting the native tree's digest reads every file again",
          "[netplay][native-tree-check]") {
    const auto root = nativeTree("native-tree-check-forget");
    const auto record = test::scratchDirectory("native-tree-check-forget-config") / "record.json";
    std::atomic<s32> hashes{0};
    NativeTreeCheck check(counted(hashes));
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    const auto digest = check.digest();
    check.forget();
    CHECK(check.poll() == State::Idle);
    CHECK(check.digest().empty());
    CHECK_FALSE(std::filesystem::exists(record));
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    CHECK(hashes == 2);
    CHECK(check.digest() == digest);
    CHECK(std::filesystem::exists(record));
}

TEST_CASE("a forgotten native asset record that could not be removed is not trusted again",
          "[netplay][native-tree-check]") {
    // A record another process holds open, or another user's that this one may read but not
    // remove, outlives forget() with stamps that still match.
    const auto root = nativeTree("native-tree-check-undeleted");
    const auto record =
        test::scratchDirectory("native-tree-check-undeleted-config") / "record.json";
    std::atomic<s32> hashes{0};
    std::atomic<bool> refuse{false};
    NativeTreeCheck check([&](const std::filesystem::path& tree, const std::stop_token& stop) {
        ++hashes;
        if (refuse) {
            throw std::runtime_error("refused");
        }
        return nativeTreeDigest(tree, stop);
    });
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    const auto digest = check.digest();
    const auto kept = readTextFile(record);
    check.forget();
    writeTextFile(record, kept);
    // A check that fails meanwhile proves nothing: the next one hashes again too.
    refuse = true;
    check.start(root, record);
    REQUIRE(settled(check) == State::Failed);
    CHECK(hashes == 2);
    refuse = false;
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    CHECK(hashes == 3);
    CHECK(check.digest() == digest);
    // Hashed again, the record is trusted as before.
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    CHECK(hashes == 3);
    NativeTreeCheck next(counted(hashes));
    next.start(root, record);
    REQUIRE(settled(next) == State::Ready);
    CHECK(hashes == 3);
}

TEST_CASE("a native asset record that cannot be saved is kept for the run",
          "[netplay][native-tree-check]") {
    const auto root = nativeTree("native-tree-check-unsaved");
    const auto config = test::scratchDirectory("native-tree-check-unsaved-config");
    writeTextFile(config / "file", "not a folder");
    const auto record = config / "file" / "record.json";
    std::atomic<s32> hashes{0};
    NativeTreeCheck check(counted(hashes));
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    CHECK(check.digest() == assetDigest(root));
    check.start(root, record);
    REQUIRE(settled(check) == State::Ready);
    CHECK(hashes == 1);
    NativeTreeCheck next(counted(hashes));
    next.start(root, record);
    REQUIRE(settled(next) == State::Ready);
    CHECK(hashes == 2);
}

TEST_CASE("the native asset notice waits for a second", "[netplay][native-tree-check]") {
    CHECK_FALSE(NativeTreeCheck::noticeDue(0.0));
    CHECK_FALSE(NativeTreeCheck::noticeDue(0.9));
    CHECK(NativeTreeCheck::noticeDue(1.1));
    CHECK(NativeTreeCheck::noticeDue(5.0));
}

} // namespace
