#include "game/level/LFPackage.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/core/Error.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"
#include "engine/io/ByteWriter.h"
#include "engine/io/File.h"
#include "engine/io/Sha256.h"

#include "game/config/LFJson.h"

namespace gdl::game {
namespace {
using Json = nlohmann::json;
using Error = LFPackageError;
constexpr u64 kMaxPackage = 2ULL << 30U;
constexpr u64 kMaxTotal = 8ULL << 30U;
constexpr u32 kMaxResource = 512U << 20U;
constexpr u32 kMaxDocument = 16U << 20U;
constexpr usize kHeaderSize = 64;
constexpr std::array<u8, 8> kMagic{'L', 'F', 'P', 'C', 'M', 'O', 'D', 0};

const std::string* text(const Json& object, std::string_view key) {
    const auto found = object.find(key);
    return found == object.end() ? nullptr : found->get_ptr<const std::string*>();
}

std::optional<u32> number(const Json& object, std::string_view key, u32 low, u32 high) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_number_unsigned()) {
        return std::nullopt;
    }
    const u64 value = found->get<u64>();
    if (value < low || value > high) {
        return std::nullopt;
    }
    return static_cast<u32>(value);
}

bool capability(std::string_view token) {
    const auto letter = [](char ch) { return ch >= 'a' && ch <= 'z'; };
    return !token.empty() && token.size() <= 63 && letter(token.front()) &&
           std::ranges::all_of(token, [&](char ch) {
               return letter(ch) || (ch >= '0' && ch <= '9') || ch == '-';
           });
}

std::optional<Error> readManifest(const Json& doc, LFManifest& out) {
    const auto* package = text(doc, "packageId");
    const auto* campaign = text(doc, "campaignId");
    const auto* profile = text(doc, "baseProfile");
    const auto* title = text(doc, "displayName");
    const auto* author = text(doc, "author");
    const auto* version = text(doc, "displayVersion");
    const auto* description = text(doc, "description");
    const auto* preview = text(doc, "previewId");
    const auto release = number(doc, "packageVersion", 1, 2'147'483'647);
    const auto tokens = doc.find("requiredCapabilities");
    if (!number(doc, "schemaVersion", 2, 2) || !release || (package == nullptr) || !lf::validId(*package) ||
        (campaign == nullptr) || !lf::validId(*campaign) || *campaign == *package || (profile == nullptr) ||
        (title == nullptr) || !lf::displayText(*title, 128, true) ||
        (author == nullptr) || !lf::displayText(*author, 128, false) ||
        (version == nullptr) || !lf::displayText(*version, 64, false) ||
        (description == nullptr) || !lf::displayText(*description, 2048, false, true) ||
        tokens == doc.end() || !tokens->is_array() || tokens->empty() || tokens->size() > 32 ||
        doc.size() != (preview ? 11U : 10U) || ((preview != nullptr) && !lf::validId(*preview))) {
        return Error::Manifest;
    }
    if (*profile != "gdl-gamecube-gune5d-r1") {
        return Error::Base;
    }
    for (const Json& item : *tokens) {
        const auto* token = item.get_ptr<const std::string*>();
        if (!token || !capability(*token) ||
            (!out.requiredCapabilities.empty() && *token <= out.requiredCapabilities.back())) {
            return Error::Manifest;
        }
        out.requiredCapabilities.push_back(*token);
    }
    if (std::ranges::find(out.requiredCapabilities, "core-01-r2") ==
        out.requiredCapabilities.end()) {
        return Error::Manifest;
    }
    out.packageId = *package;
    out.packageVersion = *release;
    out.campaignId = *campaign;
    out.displayName = *title;
    out.author = *author;
    out.displayVersion = *version;
    out.description = *description;
    if (preview) {
        out.previewId = *preview;
    }
    return std::nullopt;
}

std::optional<LFResourceKind> resourceKind(std::string_view name) {
    using Kind = LFResourceKind;
    static constexpr std::array<std::pair<std::string_view, Kind>, 7> kNames{{
        {"worlds", Kind::Worlds},
        {"objects", Kind::Objects},
        {"textures", Kind::Textures},
        {"anim", Kind::Anim},
        {"worldData", Kind::WorldData},
        {"lightmap", Kind::Lightmap},
        {"preview", Kind::Preview},
    }};
    for (const auto& [token, kind] : kNames) {
        if (name == token) {
            return kind;
        }
    }
    return std::nullopt;
}

bool digestText(std::string_view value) {
    return value.size() == 64 && std::ranges::all_of(value, [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    });
}

struct RecipeBudget {
    u64 payloadSize = 0;
    u64 consumed = 0;
    u64 outputLeft = kMaxTotal;
    usize piecesLeft = 262'144;
};

bool readPieces(const Json& pieces, LFResource& resource, RecipeBudget& budget) {
    if (!pieces.is_array() || pieces.empty() || pieces.size() > 65'536 ||
        pieces.size() > budget.piecesLeft) {
        return false;
    }
    budget.piecesLeft -= pieces.size();
    u32 remaining = resource.length;
    for (const auto& record : pieces) {
        const auto* op = text(record, "op");
        const auto length = number(record, "length", 1, remaining);
        if (!op || !length) {
            return false;
        }
        LFPiece piece;
        piece.length = *length;
        remaining -= *length;
        if (*op == "copy") {
            const auto file = number(record, "fileIndex", 0, LFBaseCatalog::kFileCount - 1);
            const auto offset = number(record, "offset", 0, 1U << 31U);
            if (record.size() != 4 || !file || !offset || *length > kMaxPackage - *offset) {
                return false;
            }
            piece.op = LFPiece::Op::Copy;
            piece.fileIndex = *file;
            piece.offset = *offset;
        } else if (*op == "authored" && record.size() == 2) {
            if (*length > budget.payloadSize - budget.consumed) {
                return false;
            }
            piece.op = LFPiece::Op::Authored;
            piece.offset = budget.consumed;
            budget.consumed += *length;
        } else if (*op != "zero" || record.size() != 2) {
            return false;
        }
        resource.pieces.push_back(piece);
    }
    if (resource.kind == LFResourceKind::Preview || resource.kind == LFResourceKind::Lightmap) {
        return remaining == 0 && pieces.size() == 1 &&
               resource.pieces.front().op == LFPiece::Op::Authored;
    }
    return remaining == 0;
}

std::optional<Error> readIndex(const Json& doc, u64 payloadSize, LFEnvelope& result) {
    const auto* base = text(doc, "baseCatalogSha256");
    const auto resources = doc.find("resources");
    if (!number(doc, "schemaVersion", 1, 1) || doc.size() != 3 || (base == nullptr) ||
        !digestText(*base) || resources == doc.end() || !resources->is_array() ||
        resources->empty() || resources->size() > 8192) {
        return Error::Index;
    }
    if (*base != LFBaseCatalog::kDigest) {
        return Error::Base;
    }
    RecipeBudget budget{payloadSize};
    const auto& previewId = result.manifest.previewId;
    std::string_view previous;
    result.resources.reserve(resources->size());
    for (const auto& record : *resources) {
        const auto* id = text(record, "resourceId");
        const auto* hash = text(record, "sha256");
        const auto* name = text(record, "kind");
        const auto kind = name ? resourceKind(*name) : std::nullopt;
        const auto length = number(record, "byteLength", 1, kMaxResource);
        const auto pieces = record.find("pieces");
        if ((id == nullptr) || !lf::validId(*id) || (hash == nullptr) || !digestText(*hash) || !kind ||
            !length || *length > budget.outputLeft || pieces == record.end()) {
            return Error::Index;
        }
        budget.outputLeft -= *length;
        LFResource resource;
        resource.id = *id;
        resource.kind = *kind;
        resource.length = *length;
        resource.sha256 = *hash;
        if (*kind == LFResourceKind::Preview) {
            const auto width = number(record, "width", 1, 1024);
            const auto height = number(record, "height", 1, 512);
            if (!result.resources.empty() || !previewId || *id != *previewId ||
                record.size() != 7 || !width || !height || *length != *width * *height * 4U) {
                return Error::Preview;
            }
            resource.width = *width;
            resource.height = *height;
        } else {
            if (previewId && (result.resources.empty() || *previewId == *id)) {
                return Error::Preview;
            }
            if (record.size() != 5 || *id <= previous) {
                return Error::Index;
            }
            previous = *id;
        }
        if (!readPieces(*pieces, resource, budget)) {
            return Error::Recipe;
        }
        result.resources.push_back(std::move(resource));
    }
    if (budget.consumed != payloadSize) {
        return Error::Recipe;
    }
    return std::nullopt;
}

enum class Pass { Listing, Inspect, Verify };

std::optional<Error> verifyBytes(FileStream& input, LFEnvelope& result, Sha256& whole,
                                 Pass pass, const LFBaseSnapshot* base,
                                 LFResourceOutput* sink) {
    std::vector<u8> buffer(usize{64} * 1024);
    for (const auto& resource : result.resources) {
        Sha256 output;
        bool direct = false;
        const bool preview = resource.kind == LFResourceKind::Preview;
        const bool verify = pass == Pass::Verify || preview;
        for (const auto& piece : resource.pieces) {
            if (piece.op != LFPiece::Op::Authored && !verify) {
                continue;
            }
            if (piece.op == LFPiece::Op::Copy) {
                if (!base) {
                    return Error::Base;
                }
                const auto* file = base->catalog().file(piece.fileIndex);
                if (!file || piece.offset > file->size ||
                    piece.length > file->size - piece.offset) {
                    return Error::Recipe;
                }
                direct = resource.pieces.size() == 1 && piece.length == file->size;
            }
            usize done = 0;
            while (done < piece.length) {
                auto chunk = std::span(buffer).first(std::min(buffer.size(), piece.length - done));
                switch (piece.op) {
                case LFPiece::Op::Authored:
                    if (input.read(chunk) != chunk.size()) {
                        return Error::File;
                    }
                    whole.update(chunk);
                    if (preview) {
                        result.preview.insert(result.preview.end(), chunk.begin(), chunk.end());
                    }
                    break;
                case LFPiece::Op::Zero: std::ranges::fill(chunk, u8{0}); break;
                case LFPiece::Op::Copy:
                    if (!base->read(piece.fileIndex, piece.offset + done, chunk)) {
                        return Error::Base;
                    }
                    break;
                }
                if (verify) {
                    output.update(chunk);
                    if (sink && !direct && !preview && !sink->append(resource, chunk)) {
                        return Error::File;
                    }
                }
                done += chunk.size();
            }
        }
        if (verify && output.hex() != resource.sha256) {
            return preview ? Error::Preview : Error::ResourceDigest;
        }
        if (sink && direct && !sink->reference(resource, resource.pieces.front().fileIndex)) {
            return Error::File;
        }
    }
    std::array<u8, 1> tail{};
    if (input.position() != input.size() || input.read(tail) != 0) {
        return Error::Size;
    }
    result.fileSha256 = whole.hex();
    return std::nullopt;
}

Expected<LFEnvelope, Error> consume(FileStream& input, Pass pass,
                                    const LFBaseSnapshot* base, LFResourceOutput* sink) {
    if (input.size() < kHeaderSize || input.size() > kMaxPackage) {
        return Unexpected(Error::Size);
    }
    input.seek(0);
    const auto bytes = input.readExact(kHeaderSize);
    ByteReader header(bytes);
    if (!std::ranges::equal(header.readBytes(kMagic.size()), kMagic) || header.readU32() != 1) {
        return Unexpected(Error::Header);
    }
    const u32 manifestSize = header.readU32();
    const u32 campaignSize = header.readU32();
    const u32 indexSize = header.readU32();
    const u64 payloadSize = header.readU64();
    const u64 prefix = u64{kHeaderSize} + manifestSize + campaignSize + indexSize;
    if (manifestSize == 0 || manifestSize > 65'536 || campaignSize == 0 ||
        campaignSize > kMaxDocument || indexSize == 0 || indexSize > kMaxDocument ||
        prefix > input.size() || payloadSize != input.size() - prefix) {
        return Unexpected(Error::Size);
    }
    const auto manifest = input.readExact(manifestSize);
    if (pass == Pass::Listing) {
        LFEnvelope hint;
        const auto metadata = lf::document(manifest);
        if (!metadata || readManifest(*metadata, hint.manifest)) {
            return Unexpected(Error::Manifest);
        }
        return hint;
    }
    const auto campaign = input.readExact(campaignSize);
    const auto index = input.readExact(indexSize);
    Sha256 documents;
    documents.update(std::span(bytes).first(32));
    Sha256 whole;
    whole.update(bytes);
    for (const auto* part : {&manifest, &campaign, &index}) {
        documents.update(*part);
        whole.update(*part);
    }
    if (!std::ranges::equal(documents.finish(), header.readBytes(32))) {
        return Unexpected(Error::DocumentDigest);
    }
    LFEnvelope result;
    result.payloadStart = prefix;
    const auto metadata = lf::document(manifest);
    if (!metadata) {
        return Unexpected(Error::Manifest);
    }
    if (const auto error = readManifest(*metadata, result.manifest)) {
        return Unexpected(*error);
    }
    auto content = lf::document(campaign);
    if (!content) {
        return Unexpected(Error::Campaign);
    }
    result.campaign = std::move(*content);
    {
        const auto records = lf::document(index);
        if (!records) {
            return Unexpected(Error::Index);
        }
        if (const auto error = readIndex(*records, payloadSize, result)) {
            return Unexpected(*error);
        }
    }
    if (const auto error = verifyBytes(input, result, whole, pass, base, sink)) {
        return Unexpected(*error);
    }
    return result;
}

Expected<LFEnvelope, Error> readTransport(FileStream& input, Pass pass,
                                         const LFBaseSnapshot* base, LFResourceOutput* sink) {
    try {
        return consume(input, pass, base, sink);
    } catch (const FileError&) {
        return Unexpected(Error::File);
    }
}
}

std::optional<std::string> LFBaseCatalog::fingerprint(std::span<const LFBaseEntry> ordered) {
    if (ordered.size() > 65'536) {
        return std::nullopt;
    }
    Sha256 hash;
    std::vector<u8> frame;
    ByteWriter writer(frame);
    writer.writeU32(static_cast<u32>(ordered.size()));
    hash.update(frame);
    u64 remaining = kMaxTotal;
    std::string_view previous;
    for (const auto& file : ordered) {
        if (file.path.empty() || file.path.size() > 1024 || file.path <= previous ||
            file.size > kMaxPackage || file.size > remaining) {
            return std::nullopt;
        }
        previous = file.path;
        remaining -= file.size;
        frame.clear();
        writer.writeU32(static_cast<u32>(file.path.size()));
        writer.writeString(file.path);
        writer.writeU64(file.size);
        writer.writeBytes(file.digest);
        hash.update(frame);
    }
    return hash.hex();
}

std::optional<LFBaseCatalog> LFBaseCatalog::verify(std::span<const LFBaseEntry> ordered) {
    if (ordered.size() != kFileCount || fingerprint(ordered) != kDigest) {
        return std::nullopt;
    }
    LFBaseCatalog result;
    result.m_files.assign(ordered.begin(), ordered.end());
    return result;
}

const LFBaseEntry* LFBaseCatalog::file(u32 index) const {
    return index < m_files.size() ? &m_files[index] : nullptr;
}

std::string lfListingId(FileStream& input) {
    const auto pack = readTransport(input, Pass::Listing, nullptr, nullptr);
    return pack ? pack->manifest.packageId : std::string{};
}

Expected<LFEnvelope, LFPackageError> inspectLFPackage(FileStream& input) {
    return readTransport(input, Pass::Inspect, nullptr, nullptr);
}

Expected<LFEnvelope, LFPackageError> readLFPackage(FileStream& input, const LFBaseSnapshot* base,
                                                  LFResourceOutput* output) {
    return readTransport(input, Pass::Verify, base, output);
}

}
