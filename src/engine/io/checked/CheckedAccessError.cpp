#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

CheckedAccessError::CheckedAccessError(AccessFault fault) noexcept : m_fault(fault) {}

AccessFault CheckedAccessError::fault() const noexcept {
    return m_fault;
}

} // namespace gdl
