#pragma once

#include <optional>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/core/Types.h"

namespace gdl {

struct ArrivedPackage {
    const AcceptedPackage& package;
    const StoredLabels& labels;
    u64 fileBytes = 0;
    u32 today = 0;
};

class StoreEntryBuilder {
public:
    static std::optional<StoreEntry> buildInstalled(const ArrivedPackage& arrived);
    static std::optional<StoreEntry> buildAdopted(const ArrivedPackage& arrived);
    static StoreEntry buildProven(StoreEntry stored, StoredLabels judged, IntakeDepth depth);
};

} // namespace gdl
