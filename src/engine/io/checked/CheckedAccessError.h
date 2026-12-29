#pragma once

#include <exception>

#include "engine/core/Types.h"

namespace gdl {

enum class AccessFault : u8 { Range, StackFull, StackEmpty };

class CheckedAccessError : public std::exception {
public:
    explicit CheckedAccessError(AccessFault fault) noexcept;

    AccessFault fault() const noexcept;

private:
    AccessFault m_fault;
};

} // namespace gdl
