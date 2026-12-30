#include "engine/addons/FindingListBuilder.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

bool isError(const Finding& finding) {
    return AddonCodeFlyweight::row(finding.code).severity == AddonCodeSeverity::Error;
}

} // namespace

FindingListBuilder::FindingListBuilder(EscapedText judgedPath)
    : m_judgedPath(std::move(judgedPath)) {}

void FindingListBuilder::add(Finding finding) {
    const bool addsAnError = isError(finding);
    if (addsAnError) {
        ++m_errors;
        if (!m_firstError) {
            m_firstError = finding.code;
        }
        if (!m_failureReason) {
            m_failureReason = AddonCodeFlyweight::row(finding.code).failureReason;
        }
    }
    if (m_listed.size() == PackageLimits::kMostFindings) {
        m_truncated = true;
        const auto lastNote = std::ranges::find_last_if_not(m_listed, isError);
        if (!addsAnError || lastNote.empty()) {
            return;
        }
        m_listed.erase(lastNote.begin());
    }
    m_listed.push_back(std::move(finding));
}

std::vector<Finding> FindingListBuilder::build() const {
    std::vector<Finding> findings = m_listed;
    if (m_truncated) {
        findings.push_back(Finding{.path = m_judgedPath, .code = AddonCode::CheckTruncated});
    }
    return findings;
}

u64 FindingListBuilder::errors() const noexcept {
    return m_errors;
}

std::optional<AddonCode> FindingListBuilder::firstError() const noexcept {
    return m_firstError;
}

std::optional<AddonWord> FindingListBuilder::failureReason() const noexcept {
    return m_failureReason;
}

FindingVerdict FindingListBuilder::verdict() const noexcept {
    if (m_failureReason) {
        return FindingVerdict::Failed;
    }
    return m_errors == 0 ? FindingVerdict::Accepted : FindingVerdict::Refused;
}

} // namespace gdl
