#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

namespace gdl {

inline constexpr usize kMostListedFindings = 100;

enum class FindingVerdict : u8 { Accepted, Refused, Failed };

class FindingListBuilder {
public:
    explicit FindingListBuilder(std::string judgedPath);

    void add(Finding finding);

    std::vector<Finding> build() const;

    u64 errors() const noexcept;
    std::optional<AddonCode> firstError() const noexcept;
    std::optional<AddonWord> failureReason() const noexcept;
    FindingVerdict verdict() const noexcept;

private:
    std::string m_judgedPath;
    std::vector<Finding> m_listed;
    bool m_truncated = false;
    u64 m_errors = 0;
    std::optional<AddonCode> m_firstError;
    std::optional<AddonWord> m_failureReason;
};

} // namespace gdl
