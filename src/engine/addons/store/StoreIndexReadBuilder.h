#pragma once

#include <new>
#include <optional>
#include <string_view>

#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/IndexShapeVisitor.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Types.h"

namespace gdl {

enum class IndexVerdict : u8 { Sound, Damaged, Newer, Unreadable };

struct IndexReading {
    IndexVerdict verdict = IndexVerdict::Unreadable;
    StoreIndexMemento index;
    usize dropped = 0;
    IndexDamage damage = IndexDamage::None;
    std::optional<VersionNumbers> neededGame;
};

class StoreIndexReadBuilder {
public:
    static IndexReading build(std::string_view text, const VersionNumbers& game, u32 today);

    template <class Read> static IndexReading readWithinMemory(const Read& read) {
        try {
            return read();
        } catch (const std::bad_alloc&) {
            return {};
        }
    }
};

} // namespace gdl
