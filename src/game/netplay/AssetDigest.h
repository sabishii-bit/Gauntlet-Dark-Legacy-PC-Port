#pragma once

#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>

namespace gdl::game {
/** The framing tag that opens the digest's hash. */
constexpr std::string_view kNativeTreeFormat = "gdl-native-tree-v1";
/** The framing tag that opens the stamps' hash. */
constexpr std::string_view kNativeStampsFormat = "gdl-native-stamps-v1";

/** Canonical native-tree digest shared with the development harness. Throws on ambiguity,
 * links, mutation or cancellation. Run on a worker, never on the frame thread. */
std::string assetDigest(const std::filesystem::path& root, const std::stop_token& stop = {});

/** The native tree's digest, and the stamps of the files it read. */
struct HashedNativeTree {
    std::string digest;
    std::string stamps; ///< as assetStamps gives them, each file's taken before it was read
};
/** assetDigest, with the stamps of the very files it read, so stamps that match later vouch
 * for the bytes hashed. The same refusals; on a worker, never on the frame thread. */
HashedNativeTree nativeTreeDigest(const std::filesystem::path& root,
                                  const std::stop_token& stop = {});

/** A fingerprint of the native tree's names, sizes, write times and, where the system offers
 * them, change times and file identities: this machine's key for a digest it has already
 * taken, never compared with another machine's. The same refusals as assetDigest. */
std::string assetStamps(const std::filesystem::path& root, const std::stop_token& stop = {});
} // namespace gdl::game
