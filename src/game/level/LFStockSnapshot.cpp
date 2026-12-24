#include "game/level/LFStockSnapshot.h"

#include <bit>
#include <algorithm>
#include <atomic>
#include <bitset>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Strings.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/Sha256.h"
#include "engine/platform/FileIdentity.h"
#include "engine/platform/Paths.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace gdl::game {
namespace {
namespace fs = std::filesystem;

bool plain(const fs::path& path) {
#ifdef _WIN32
    const auto flags = GetFileAttributesW(path.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
#else
    return !fs::is_symlink(fs::symlink_status(path));
#endif
}

bool plainParents(const fs::path& path) {
    if (!path.is_absolute() || path.lexically_normal() != path) {
        return false;
    }
    auto part = path.root_path();
    for (const auto& component : path.relative_path()) {
        part /= component;
        if (!plain(part)) {
            return false;
        }
    }
    return true;
}

using Copies = std::bitset<LFBaseCatalog::kFileCount>;

Copies inputs(const LFEnvelope& pack) {
    Copies selected;
    // The independent Tower and Fields comparators also inspect the originals
    // when a recipe replaces their entire output with authored bytes.
    for (const u32 index : {162U, 163U, 164U, 192U, 193U, 194U, 312U, 313U, 314U, 315U,
                      316U, 317U, 318U, 319U, 412U, 413U, 414U, 415U, 2476U, 2477U}) {
        selected.set(index);
    }
    for (const auto& resource : pack.resources) {
        for (const auto& piece : resource.pieces) {
            if (piece.op == LFPiece::Op::Copy && piece.fileIndex < selected.size()) {
                selected.set(piece.fileIndex);
            }
        }
    }
    return selected;
}

bool captureFile(const fs::path& from, const fs::path& to, LFBaseEntry& entry,
                 std::span<u8> buffer) {
    const auto identity = fileIdentity(from);
    if (!identity || !plain(from)) {
        return false;
    }
    FileStream source(from);
    if (source.size() != entry.size) {
        return false;
    }
    std::ofstream out;
    if (!to.empty()) {
        out.open(to, std::ios::binary | std::ios::noreplace);
        if (!out) {
            return false;
        }
    }
    Sha256 hash;
    while (source.position() < entry.size) {
        const u64 count = std::min<u64>(buffer.size(), entry.size - source.position());
        auto chunk = buffer.first(static_cast<usize>(count));
        if (source.read(chunk) != count) {
            return false;
        }
        hash.update(chunk);
        if (out.is_open()) {
            out.write(std::bit_cast<const char*>(chunk.data()), static_cast<std::streamsize>(count));
            if (!out) {
                return false;
            }
        }
    }
    if (out.is_open()) {
        out.close();
    }
    entry.digest = hash.finish();
    return out.good() && fileIdentity(from) == identity && source.read(buffer.first(1)) == 0;
}
}

std::unique_ptr<LFStockSnapshot> LFStockSnapshot::capture(const fs::path& gauntlet,
                                                         const fs::path& destination,
                                                         std::string* failure,
                                                         const Selection* selection) {
    const auto reason = [&](const char* message) {
        if (failure) {
            *failure = message;
        }
    };
    try {
        reason("Check data and staging paths for links");
        if (!plainParents(gauntlet) || !plainParents(destination.parent_path()) ||
            destination.filename().empty() || destination.lexically_normal() != destination) {
            return {};
        }
        reason("Restore the original revision 1 game files");
        const bool playing = (selection != nullptr) && selection->pinStream;
        if (playing && (!selection->pinStream(gauntlet / "STREAMS", true) ||
                        !selection->pinStream(gauntlet / "VQMOVIES", true))) {
            return {};
        }
        std::map<std::string, fs::path> files;
        usize visited = 0;
        for (const auto& item : fs::recursive_directory_iterator(gauntlet)) {
            const auto& path = item.path();
            if (++visited > 65'536 || !plain(path)) {
                return {};
            }
            if (item.is_directory()) {
                continue;
            }
            const auto relative = path.lexically_relative(gauntlet);
            auto name = paths::utf8(relative);
            std::ranges::replace(name, '\\', '/');
            if (!item.is_regular_file() || fs::hard_link_count(path) != 1 ||
                name.size() > 1024 || files.size() >= LFBaseCatalog::kFileCount ||
                !files.emplace(toLowerAscii(name), relative).second) {
                return {};
            }
        }
        if (files.size() != LFBaseCatalog::kFileCount) {
            return {};
        }
        reason("Check game read access and staging space");
        if (!fs::create_directory(destination)) {
            return {};
        }
        std::unique_ptr<LFStockSnapshot> snapshot(new LFStockSnapshot);
        std::vector<LFBaseEntry> entries;
        std::vector<fs::path> sources;
        std::vector<usize> order;
        entries.reserve(files.size());
        sources.reserve(files.size());
        order.reserve(files.size());
        snapshot->m_files.reserve(files.size());
        const auto needed = selection ? inputs(selection->package) : Copies{};
        fs::path lastDirectory;
        u64 remaining = 1'270'809'886;
        for (const auto& [name, relative] : files) {
            const auto from = gauntlet / relative;
            const bool stream = name.starts_with("streams/") || name.starts_with("vqmovies/");
            if (playing && stream && !selection->pinStream(from, false)) {
                reason("Close other tools using game media");
                return {};
            }
            fs::path to;
            // Native comparisons are made against the verified snapshot, never a
            // second read from the installation or a donor nominated by the package.
            const bool donor = (selection != nullptr) && selection->package.manifest.native() &&
                (name.starts_with("wdata/") || name.starts_with("items/") ||
                 (name.starts_with("levels/") && name.ends_with("/worlds.ps2")));
            if (!selection || donor || needed.test(entries.size()) || (playing && !stream)) {
                to = destination / relative;
                if (to.parent_path() != lastDirectory) {
                    lastDirectory = to.parent_path();
                    fs::create_directories(lastDirectory);
                }
            }
            const u64 size = fs::file_size(from);
            if (size > remaining) {
                reason("Unsupported data. Restore revision 1");
                return {};
            }
            remaining -= size;
            order.push_back(entries.size());
            entries.push_back({name, size, {}});
            sources.push_back(from);
            snapshot->m_files.push_back(std::move(to));
        }
        if (remaining != 0) {
            reason("Unsupported data. Restore revision 1");
            return {};
        }

        // The order of the verified catalog never depends on completion order.
        // Paths, pinning and space budgets are fixed before any parallel reads.
        std::ranges::sort(order, [&](usize a, usize b) { return entries[a].size > entries[b].size; });
        std::atomic<usize> cursor{0};
        const auto capture = [&] {
            std::vector<u8> buffer(usize{256} * 1024);
            for (;;) {
                const auto slot = cursor.fetch_add(1, std::memory_order_relaxed);
                if (slot >= order.size()) {
                    return true;
                }
                const auto i = order[slot];
                if (!captureFile(sources[i], snapshot->m_files[i], entries[i], buffer)) {
                    cursor.store(order.size(), std::memory_order_relaxed);
                    return false;
                }
            }
        };
        const auto count = std::clamp(std::thread::hardware_concurrency(), 1U, 4U);
        std::vector<std::future<bool>> readers;
        for (unsigned int i = 1; i < count; ++i) {
            readers.push_back(std::async(std::launch::async, capture));
        }
        if (!capture()) {
            return {};
        }
        for (auto& reader : readers) {
            if (!reader.get()) {
                return {};
            }
        }
        reason("Unsupported data. Restore revision 1");
        snapshot->m_catalog = LFBaseCatalog::verify(entries);
        if (!snapshot->m_catalog) {
            return {};
        }
        reason("");
        return snapshot;
    } catch (const std::system_error&) {
        reason("Check read access and staging permissions");
        return {};
    } catch (const FileError&) {
        return {};
    }
}

bool LFStockSnapshot::read(u32 index, u64 offset, std::span<u8> destination) const {
    if (index >= m_files.size() || m_files[index].empty()) {
        return false;
    }
    if (m_index != index) {
        m_index.reset();
        m_stream.emplace(m_files[index]);
        m_index = index;
    }
    if (m_stream->position() != offset) {
        m_stream->seek(offset);
    }
    return m_stream->read(destination) == destination.size();
}

}
