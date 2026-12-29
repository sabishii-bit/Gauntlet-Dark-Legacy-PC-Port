#pragma once

#include <stdexcept>
#include <string>

#include "engine/core/Types.h"

namespace gdl {

class FileError : public std::runtime_error {
public:
    explicit FileError(const std::string& message, s32 systemError = 0)
        : std::runtime_error(message), m_systemError(systemError) {}

    s32 systemError() const noexcept { return m_systemError; }

private:
    s32 m_systemError;
};

/** File contents do not match the format the reader expects. */
class FormatError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

} // namespace gdl
