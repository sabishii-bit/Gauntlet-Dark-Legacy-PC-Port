#pragma once

#include <filesystem>
#include <optional>
#include <span>

#include "engine/addons/package/PackageSource.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

namespace gdl {

class PackageFileAdapter final : public PackageSource {
public:
    explicit PackageFileAdapter(const std::filesystem::path& path);

    SourceByteCount fileBytes() override;
    SourceByteCount read(std::span<u8> window) override;

private:
    std::optional<FileStream> m_stream;
    SourceByteCount m_length;
};

} // namespace gdl
