#include "expansions/shared/app/LegendsConsoleWords.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

#include "engine/core/Assert.h"
#include "engine/core/Strings.h"
#include "engine/platform/Paths.h"

#include "game/console/ConsoleForm.h"
#include "game/console/ConsoleReach.h"
#include "game/console/ConsoleWords.h"
#include "game/console/DevConsole.h"
#include "game/console/GotoRequest.h"
#include "game/online/ExpansionStages.h"
#include "game/scenes/SharedConsoleVerbs.h"

namespace gdl::game {

namespace {
constexpr std::array<LegendsPlatform, 2> kPlatforms{LegendsPlatform::N64,
                                                    LegendsPlatform::Dreamcast};

std::optional<u8> roomWorlds(const LegendsConsoleAccess& access) {
    return access.roomExpansions ? access.roomExpansions() : std::nullopt;
}

std::vector<std::string> availableMaps(const LegendsConsoleAccess& access, LegendsPlatform platform,
                                       std::optional<u8> room) {
    if (!room) {
        return access.mapNames(platform);
    }
    if ((*room & (1U << static_cast<u8>(platform))) == 0) {
        return {};
    }
    const auto maps = ExpansionStages::maps(platform);
    return {maps.begin(), maps.end()};
}

class LegendsGotoForm final : public ConsoleForm {
public:
    explicit LegendsGotoForm(LegendsConsoleAccess access) : m_access(std::move(access)) {}

    bool claims(Arguments arguments) const override {
        const auto request = parseGoto(arguments);
        return request.has_value() && request->expansionTravel();
    }
    bool deferToSharedCommand() const override { return true; }
    ConsoleReach reach() const override { return ConsoleReach::OfflineOnly; }
    void run(DevConsole& console, Arguments arguments) override {
        const auto request = parseGoto(arguments);
        GDL_VERIFY(request.has_value() && request->expansionTravel(),
                   "goto's Legends form claims its own words alone");
        if (request->back) {
            m_access.close(console);
            return;
        }
        const std::string& name = *request->legends;
        const std::optional<LegendsPlatform> platform =
            request->platform.has_value() ? legendsPlatformOf(*request->platform) : std::nullopt;
        const bool path = name.find_first_of("/\\") != std::string::npos;
        if (path && !platform.has_value()) {
            console.print("Name the platform with a path: goto n64|dreamcast <path>");
            return;
        }
        const auto found = path ? std::optional{std::pair{*platform, paths::fromUtf8(name)}}
                                : m_access.find(name, platform);
        if (!found.has_value()) {
            // Neither a level nor an installed Legends map: list maps names both.
            console.print(
                std::format("No level or Legends map named {}; list maps names them", name));
            return;
        }
        m_access.open(console, found->first, found->second, !request->preview);
    }
    std::string_view summaryForm() const override {
        return roomWorlds(m_access) ? "<legends map>" : "<legends map> [preview]";
    }
    std::vector<std::pair<std::string, std::string>> usageRows() const override {
        if (roomWorlds(m_access)) {
            return {{"goto <legends map>", "takes the party to a Legends map in this room"},
                    {"goto n64|dreamcast <map>", "the same, naming the map's platform"},
                    {"goto back", "returns the party to the Dark Legacy Tower"}};
        }
        std::vector<std::pair<std::string, std::string>> rows;
        rows.reserve(GotoRequest::kLegendsUsageRows.size());
        for (const auto& [form, what] : GotoRequest::kLegendsUsageRows) {
            rows.emplace_back(form, what);
        }
        return rows;
    }
    std::string_view usageNote() const override {
        return roomWorlds(m_access) ? "list maps names the levels available in this room."
                                    : GotoRequest::kLegendsUsageNote;
    }
    std::string_view refusal() const override {
        const SharedConsoleVerb* verb = sharedConsoleVerb("goto");
        return verb != nullptr ? verb->offlineOnlyRefusal() : std::string_view{};
    }
    ConsoleWords words(Arguments arguments) const override {
        const auto room = roomWorlds(m_access);
        if (arguments.size() > 1) {
            if (room) {
                const auto platform = legendsPlatformOf(arguments.front());
                if (arguments.size() == 2 && platform) {
                    return {.keywords = {}, .names = availableMaps(m_access, *platform, room)};
                }
                return {};
            }
            return arguments.size() == 2 ? ConsoleWords{.keywords = {"preview"}, .names = {}}
                                         : ConsoleWords{};
        }
        ConsoleWords offered{.keywords = {"back"}, .names = {}};
        for (const LegendsPlatform platform : kPlatforms) {
            const auto names = availableMaps(m_access, platform, room);
            offered.names.insert(offered.names.end(), names.begin(), names.end());
        }
        return offered;
    }
    bool listed() const override {
        if (const auto room = roomWorlds(m_access)) {
            return *room != 0;
        }
        return m_access.visiting() || m_access.installed(false);
    }

private:
    LegendsConsoleAccess m_access;
};
} // namespace

std::optional<LegendsPlatform> legendsPlatformOf(std::string_view word) {
    const std::string name = toLowerAscii(word);
    if (name == "n64") {
        return LegendsPlatform::N64;
    }
    if (name == "dreamcast" || name == "dc") {
        return LegendsPlatform::Dreamcast;
    }
    return std::nullopt;
}

std::string_view legendsPlatformName(LegendsPlatform platform) {
    return platform == LegendsPlatform::N64 ? "N64" : "Dreamcast";
}

std::vector<std::string> legendsMapLines(LegendsPlatform platform,
                                         std::span<const std::string> names) {
    if (names.empty()) {
        return {};
    }
    // A realm's maps share their name up to the number that ends it (castle1, castle3;
    // levela1, levela2): each realm takes a line, in the order its first map is named.
    const auto realmOf = [](std::string_view name) {
        usize end = name.size();
        while (end > 0 && name[end - 1] >= '0' && name[end - 1] <= '9') {
            --end;
        }
        return end > 0 ? name.substr(0, end) : name;
    };
    std::vector<std::pair<std::string_view, std::string>> realms;
    usize widest = 0;
    for (const std::string& name : names) {
        const std::string_view realm = realmOf(name);
        auto found =
            std::ranges::find(realms, realm, &std::pair<std::string_view, std::string>::first);
        if (found == realms.end()) {
            realms.emplace_back(realm, std::string{});
            found = std::prev(realms.end());
            widest = std::max(widest, realm.size());
        }
        found->second += found->second.empty() ? "" : ", ";
        found->second += name;
    }
    std::vector<std::string> lines;
    lines.reserve(realms.size() + 1);
    lines.push_back(std::format("{} Legends maps (goto <name>):", legendsPlatformName(platform)));
    for (const auto& [realm, maps] : realms) {
        lines.push_back(std::format("  {:<{}} {}", std::format("{}:", realm), widest + 1, maps));
    }
    return lines;
}

void registerLegendsConsoleWords(ConsoleHost& host, ConsoleListings& listings,
                                 LegendsConsoleAccess access) {
    // unlock_tower in a native world walked offline opens that world's own tower; elsewhere the
    // shared verb answers it.
    auto unlockTower = std::make_unique<LambdaForm>(
        ConsoleReach::OfflineOnly, std::string{},
        [walkingNative = access.walkingNative](ConsoleForm::Arguments /*arguments*/) {
            return walkingNative();
        },
        [unlock = access.unlockTower](DevConsole& console, ConsoleForm::Arguments /*arguments*/) {
            unlock(console);
        });
    auto maps =
        std::make_unique<LambdaListing>("maps", std::nullopt, [access](ConsoleListing::Arguments) {
            const auto room = roomWorlds(access);
            if (!room) {
                access.installed(true);
            }
            std::vector<std::string> lines;
            for (const LegendsPlatform platform : kPlatforms) {
                const auto names = availableMaps(access, platform, room);
                const std::vector<std::string> platformLines = legendsMapLines(platform, names);
                lines.insert(lines.end(), platformLines.begin(), platformLines.end());
            }
            return lines;
        });
    host.addForm("goto", std::make_unique<LegendsGotoForm>(std::move(access)));
    host.addForm("unlock_tower", std::move(unlockTower));
    listings.add(std::move(maps));
}

} // namespace gdl::game
