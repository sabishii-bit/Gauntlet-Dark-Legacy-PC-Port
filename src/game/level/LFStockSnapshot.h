#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "game/level/LFPackage.h"

namespace gdl::game {

/** A private, initially absent destination belongs to the caller. Only expose the copied
 * bytes after their entire inventory agrees with the independently pinned revision. */
class LFStockSnapshot final : public LFBaseSnapshot {
public:
    /** Install copies reconstruction inputs and native comparison files. A live session
     * also needs the gameplay tree. Only the original streaming directories and files
     * can be omitted from that tree, and only while the caller keeps them pinned. */
    struct Selection {
        const LFEnvelope& package;
        std::function<bool(const std::filesystem::path&, bool directory)> pinStream;
    };

    static std::unique_ptr<LFStockSnapshot> capture(const std::filesystem::path& gauntlet,
                                                    const std::filesystem::path& destination,
                                                    std::string* failure = nullptr,
                                                    const Selection* selection = nullptr);

    const LFBaseCatalog& catalog() const override { return *m_catalog; }
    bool read(u32 index, u64 offset, std::span<u8> destination) const override;
    const std::filesystem::path& path(u32 index) const { return m_files.at(index); }

private:
    LFStockSnapshot() = default;
    std::vector<std::filesystem::path> m_files;
    std::optional<LFBaseCatalog> m_catalog;
    mutable std::optional<u32> m_index;
    mutable std::optional<FileStream> m_stream;
};

}
