#pragma once

#include <algorithm>
#include <filesystem>
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreSoundnessRuleChain.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl::test {

inline constexpr std::string_view kDrawnArrival = "incoming/*.part";

inline constexpr SystemRefusal kPassingRefusal{
    .number =
        std::ranges::find(kRefusalNumbers, RefusalMeaning::Held, &RefusalNumber::meaning)->number};

struct StoreStage {
    StoreFileSystem& fileSystem;
    StoreClock& clock;
    const std::filesystem::path& root;
};

struct StoreActEnd {
    bool succeeds = false;
    std::string code;
    std::optional<std::string> indexInMemory = std::nullopt;
};

using StoreAct = std::function<StoreActEnd(const StoreStage&)>;
using StoreLayout = std::function<void(const std::filesystem::path& root)>;

enum class ListAfterwards : u8 { AsBefore, AsAfter, Halfway };

struct PlannedRefusalEnd {
    std::string code = "store.unwritable";
    bool succeeds = false;
    bool endsTheAct = true;
    ListAfterwards list = ListAfterwards::AsBefore;
};

struct PlannedCall {
    StoreCallKind kind = StoreCallKind::Look;
    std::string names;
    ListAfterwards afterStop = ListAfterwards::AsBefore;
    PlannedRefusalEnd refused = {};
    std::optional<usize> tries = std::nullopt;
};

enum class OpeningStops : u8 { None, BeforeEachCall, AtEachStep };

struct StoreActPlan {
    StoreLayout lay;
    StoreAct act;
    std::vector<PlannedCall> calls;
    StoreAct open = nullptr;
    StoreLayout layHalfway = nullptr;
    PlayersWish wish = {};
    bool canBeRepeated = true;
    OpeningStops openingStops = OpeningStops::AtEachStep;
    RefusalPatience patience = kSystemRefusalPatience;
};

struct StepComplaint {
    std::string step;
    StoreComplaint complaint;

    bool operator==(const StepComplaint&) const = default;
};

std::ostream& operator<<(std::ostream& out, const StepComplaint& complaint);

struct StepReport {
    usize runs = 0;
    usize openingRuns = 0;
    std::vector<StepComplaint> complaints;
};

class StoreStepIterator {
public:
    static StepReport iterate(const StoreActPlan& plan);
};

} // namespace gdl::test
