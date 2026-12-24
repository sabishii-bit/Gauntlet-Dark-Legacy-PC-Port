#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {
class FileStream;
}

namespace gdl::game {

/** One observed file of the verified, read-only Gauntlet extraction. Paths are relative to
 * that root, with slash separators and ASCII letters already folded to lowercase. */
struct LFBaseEntry {
    std::string path;
    u64 size = 0;
    std::array<u8, 32> digest{};
};

/** The inventory is independent of package input. Only the pinned, canonical inventory
 * can supply lengths for copy operations. Its indices never enumerate other directories. */
class LFBaseCatalog {
public:
    static constexpr std::string_view kDigest =
        "9be64f58ecc3313371e965ed75daf3273cd271d2a839b9baa3257fb3df7648a2";

    static constexpr u32 kFileCount = 2481;
    static std::optional<std::string> fingerprint(std::span<const LFBaseEntry> ordered);
    static std::optional<LFBaseCatalog> verify(std::span<const LFBaseEntry> ordered);
    const LFBaseEntry* file(u32 index) const;

private:
    LFBaseCatalog() = default;
    std::vector<LFBaseEntry> m_files;
};

/** Installed data owner supplies only byte ranges from its verified immutable snapshot.
 * Neither the package nor its reader may ask the owner to open a named path. */
class LFBaseSnapshot {
public:
    virtual ~LFBaseSnapshot() = default;
    virtual const LFBaseCatalog& catalog() const = 0;
    virtual bool read(u32 index, u64 offset, std::span<u8> destination) const = 0;
};

struct LFManifest {
    std::string packageId;
    u32 packageVersion = 0;
    std::string campaignId;
    std::string displayName;
    std::string author;
    std::string displayVersion;
    std::string description;
    std::vector<std::string> requiredCapabilities;
    std::optional<std::string> previewId;

    // The reader already requires core-01-r2. Unknown tokens remain visible for diagnostics.
    bool gameplay() const {
        return requiredCapabilities.size() == 2 && requiredCapabilities[0] == "core-01-r2" &&
               requiredCapabilities[1] == "gameplay-01-r1";
    }
    bool stockRoutes() const {
        return !requiredCapabilities.empty() && requiredCapabilities.back() == "stock-routes-01-r1";
    }
    bool routes() const {
        const usize tail = stockRoutes() ? 2 : 1;
        return requiredCapabilities.size() >= tail &&
               requiredCapabilities[requiredCapabilities.size() - tail] == "routes-01-r1";
    }
    bool hub() const {
        return requiredCapabilities.size() > 1 && requiredCapabilities[1] == "hub-01-r1";
    }
    bool media() const {
        const usize at = hub() ? 2 : 1;
        return requiredCapabilities.size() > at && requiredCapabilities[at] == "media-01-r1";
    }
    bool native() const {
        const usize index = 1U + static_cast<usize>(hub()) + static_cast<usize>(media());
        return requiredCapabilities.size() == index + 1 + static_cast<usize>(routes()) + static_cast<usize>(stockRoutes()) &&
               requiredCapabilities[0] == "core-01-r2" &&
               requiredCapabilities[index] == "native-01-r1";
    }
    bool supported() const { return requiredCapabilities.size() == 1 || gameplay() || native(); }
};

enum class LFResourceKind { Worlds, Objects, Textures, Anim, WorldData, Lightmap, Preview };

struct LFPiece {
    enum class Op { Copy, Authored, Zero };
    Op op = Op::Zero;
    u32 length = 0;
    u32 fileIndex = 0; ///< only Copy
    u64 offset = 0;    ///< base file for Copy, package payload for Authored
};

struct LFResource {
    std::string id;
    LFResourceKind kind = LFResourceKind::Worlds;
    u32 length = 0;
    std::string sha256;
    std::vector<LFPiece> pieces;
    u32 width = 0; ///< preview only
    u32 height = 0;
};

/** MOD-01 transport evidence only. The campaign document still needs its versioned CORE
 * reader, capability checks, resource binding and native validation before admission. */
struct LFEnvelope {
    LFManifest manifest;
    nlohmann::json campaign;
    std::vector<LFResource> resources;
    std::vector<u8> preview;
    u64 payloadStart = 0;
    std::string fileSha256;
};

enum class LFPackageError {
    File,
    Header,
    Size,
    DocumentDigest,
    Manifest,
    Base,
    Campaign,
    Index,
    Recipe,
    Preview,
    ResourceDigest
};

/** Unverified grouping hint for the library. Reads at most the header and manifest. */
std::string lfListingId(FileStream& input);

/** Inspect framing, documents, recipe cursors, whole-file digest and preview. A successful
 * inspection says nothing about the availability or contents of referenced base files. */
Expected<LFEnvelope, LFPackageError> inspectLFPackage(FileStream& input);

/** Receives uncommitted, bounded bytes. Discard the entire private staging area on failure.
 * A verified whole-file reference continues to use its base index directly. */
class LFResourceOutput {
public:
    virtual ~LFResourceOutput() = default;
    virtual bool append(const LFResource& resource, std::span<const u8> bytes) = 0;
    virtual bool reference(const LFResource& resource, u32 fileIndex) = 0;
};

/** Consume one already opened input, verifying the documents and streaming every output
 * digest without staging files. Without a snapshot only self-contained recipes can pass. */
Expected<LFEnvelope, LFPackageError> readLFPackage(FileStream& input,
                                                  const LFBaseSnapshot* base = nullptr,
                                                  LFResourceOutput* output = nullptr);

}
