#pragma once

#include <string>

#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

class PackageTextAdapter {
public:
    void take(u8 character);
    void take(const CheckedBytesProxy& characters);

    const std::string& text() const noexcept;

private:
    std::string m_text;
    usize m_taken = 0;
};

} // namespace gdl
