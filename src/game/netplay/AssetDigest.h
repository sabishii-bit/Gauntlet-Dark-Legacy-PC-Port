#pragma once

#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl::game {
/** The framing tag that opens the digest's hash. */
inline constexpr std::string_view kNativeTreeFormat = "gdl-native-tree-v1";
/** The framing tag that opens the stamps' hash. */
inline constexpr std::string_view kNativeStampsFormat = "gdl-native-stamps-v1";

/** How far a look over the native tree has come. */
struct NativeTreeProgress {
    /** Listing names the files, Comparing takes their stamps, Reading hashes their bytes. */
    enum class Stage : u8 { Listing, Comparing, Reading };
    Stage stage = Stage::Listing;
    usize files = 0;      ///< the files listed, compared or read so far, the one in hand included
    usize totalFiles = 0; ///< the tree's files, once listed
    u64 bytes = 0;        ///< the bytes read so far, while Reading
    u64 totalBytes = 0;   ///< the listed files' sizes, while Reading
    std::string file;     ///< the file in hand, relative to the tree, as named on disk
    bool operator==(const NativeTreeProgress&) const = default;
};
/** Told of each step of a look over the native tree, on the worker taking it. */
using NativeTreeReport = std::function<void(const NativeTreeProgress&)>;

/** Canonical native-tree digest shared with the development harness. Throws on ambiguity,
 * links, mutation or cancellation. Run on a worker, never on the frame thread. */
std::string assetDigest(const std::filesystem::path& root, const std::stop_token& stop = {});

/** The native tree's digest, and the stamps of the files it read. */
struct HashedNativeTree {
    std::string digest;
    std::string stamps; ///< as assetStamps gives them, each file's taken before it was read
};
/** assetDigest, with the stamps of the very files it read, so stamps that match later vouch
 * for the bytes hashed. The same refusals; on a worker, never on the frame thread. `report`
 * hears of each file listed, each file opened and each chunk read. */
HashedNativeTree nativeTreeDigest(const std::filesystem::path& root,
                                  const std::stop_token& stop = {},
                                  const NativeTreeReport& report = {});

/** A fingerprint of the native tree's names, sizes, write times and, where the system offers
 * them, change times and file identities: this machine's key for a digest it has already
 * taken, never compared with another machine's. The same refusals as assetDigest. `report`
 * hears of each file listed and each file stamped. */
std::string assetStamps(const std::filesystem::path& root, const std::stop_token& stop = {},
                        const NativeTreeReport& report = {});
} // namespace gdl::game
