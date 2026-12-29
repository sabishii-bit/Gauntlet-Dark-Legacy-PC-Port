#include "engine/addons/PackageFileAdapter.h"

#include <stdexcept>

#include "engine/core/Error.h"

namespace gdl {

namespace {

constexpr s32 kNoKnownNumber = 0;

template <typename Request> SourceByteCount answerTo(const Request& request) {
    try {
        return {.bytes = request()};
    } catch (const FileError& error) {
        return {.systemError = error.systemError()};
    } catch (const std::runtime_error&) {
        return {.systemError = kNoKnownNumber};
    }
}

} // namespace

PackageFileAdapter::PackageFileAdapter(const std::filesystem::path& path)
    : m_length(answerTo([&] { return m_stream.emplace(path).size(); })) {}

SourceByteCount PackageFileAdapter::fileBytes() {
    return m_length;
}

SourceByteCount PackageFileAdapter::read(std::span<u8> window) {
    if (!m_stream.has_value()) {
        return m_length;
    }
    return answerTo([&] { return m_stream->read(window); });
}

} // namespace gdl
