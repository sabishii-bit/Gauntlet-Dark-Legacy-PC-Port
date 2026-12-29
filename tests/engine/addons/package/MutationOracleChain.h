#pragma once

#include <array>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/core/Types.h"

namespace gdl::test {

struct MutantVerdict {
    bool accepted = false;
    std::vector<std::string> faults;
};

class MutationOracleChain {
public:
    using Reader = std::function<IntakeResult(std::span<const u8>, IntakeDepth)>;

    MutationOracleChain(const ManifestTables& tables, std::span<const u8> base, Reader reader = {});

    MutantVerdict judge(std::span<const u8> mutant) const;

private:
    struct Reading;

    IntakeResult answerTo(std::span<const u8> mutant, IntakeDepth depth) const;
    Reading readingOf(std::span<const u8> mutant, IntakeDepth depth) const;
    static void judgeAnswer(const Reading& reading, std::vector<std::string>& faults);
    static void judgeMemory(const Reading& reading, std::vector<std::string>& faults);
    void judgeRepetition(const Reading& reading, std::vector<std::string>& faults) const;
    void judgeCopy(const Reading& reading, std::vector<std::string>& faults) const;
    void judgeIdentity(const Reading& reading, std::vector<std::string>& faults) const;
    void judgeDepths(const Reading& reading, std::vector<std::string>& faults) const;

    ManifestTables m_tables;
    PackageKindCatalog m_kinds;
    Reader m_reader;
    std::vector<u8> m_base;
    std::array<u8, 32> m_baseId;
};

} // namespace gdl::test
