#pragma once

#include <functional>
#include <memory>
#include <optional>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

enum class LockPatience : u8 { EndsAfterTries, WaitsForHolder };

struct StoreLockRequest {
    LockPatience patience = LockPatience::EndsAfterTries;
    std::function<void()> waitingBegins = nullptr;
    RefusalPatience deniedPatience = kSystemRefusalPatience;
};

struct StoreLockTaking {
    std::unique_ptr<const HeldStoreLock> lock = nullptr;
    std::optional<AddonCode> code = std::nullopt;
    std::optional<SystemRefusal> refusal = std::nullopt;
};

class StoreLockProxy final : public HeldStoreLock {
public:
    static StoreLockTaking take(const StoreFolderFacade& folder, StoreClock& clock,
                                const StoreLockRequest& request);

    explicit StoreLockProxy(std::unique_ptr<const HeldStoreLock> taken) noexcept;
    ~StoreLockProxy() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(StoreLockProxy);

    bool isStillAtItsName() const override;

private:
    std::unique_ptr<const HeldStoreLock> m_taken;
    mutable bool m_hasMoved = false;
};

} // namespace gdl
