#pragma once

#include <cstdio>
#include <mutex>
#include <optional>
#include <set>
#include <string>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/core/Types.h"

#include "game/addons/RunnableAddon.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayFinding.h"
#include "game/addons/play/PlaySetVerdict.h"

namespace gdl::game {

class RunFindingObserver {
public:
    RunFindingObserver(std::FILE* output, const RunnableAddon* folder);

    void takeFinding(const PlayFinding& finding);
    void takeFinding(const SetFinding& finding);
    void takePlacement(const PlacementNote& note);

private:
    struct PrintedFolder {
        std::string id;
        EscapedText path;
    };

    struct Cause {
        std::string addon;
        std::string told;
        std::string subject;
        std::string level;

        auto operator<=>(const Cause& other) const = default;
    };

    static std::optional<PrintedFolder> printedFolder(const RunnableAddon* folder);

    void tell(const Cause& cause, const Finding& finding, const std::string& place);
    void print(Finding finding);
    void write(const std::string& line);

    std::mutex m_mutex;
    std::FILE* m_output;
    std::optional<PrintedFolder> m_folder;
    std::set<Cause> m_told;
    usize m_printed = 0;
};

} // namespace gdl::game
