#include "engine/addons/store/PlannedCallsBuilder.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreStepIterator.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

namespace gdl::test {

using recovered::kTriesToTheEnd;

const PlannedCall PlannedCallsBuilder::kCompareLock{.kind = StoreCallKind::CompareLock,
                                                    .names = "lock"};
const PlannedCall PlannedCallsBuilder::kListRoot{.kind = StoreCallKind::List, .names = "."};
const PlannedCall PlannedCallsBuilder::kListPackages{.kind = StoreCallKind::List,
                                                     .names = "packages"};
const PlannedCall PlannedCallsBuilder::kListReceived{.kind = StoreCallKind::List,
                                                     .names = "received"};

PlannedCallsBuilder& PlannedCallsBuilder::endsWith(std::string_view code,
                                                   const std::vector<PlannedCall>& calls) {
    return add(calls, {.code = std::string(code)});
}

PlannedCallsBuilder& PlannedCallsBuilder::tellsAfter(std::string_view code,
                                                     const std::vector<PlannedCall>& calls) {
    return add(calls, {.code = std::string(code), .succeeds = true});
}

PlannedCallsBuilder& PlannedCallsBuilder::goesOnAfter(const std::vector<PlannedCall>& calls) {
    return add(calls, {.code = "", .succeeds = true, .endsTheAct = false});
}

PlannedCallsBuilder& PlannedCallsBuilder::judgesTheRoot() {
    const std::filesystem::path home =
        opened::installationBeside(HostileFolderBuilder("store-steps").path() / "store");
    return endsWith("store.root-refused", {{.kind = StoreCallKind::Look,
                                            .names = paths::genericUtf8(home / ".gdl-launcher")}})
        .goesOnAfter({{.kind = StoreCallKind::Look, .names = paths::genericUtf8(home / "addons")}})
        .endsWith("store.unwritable", {kListRoot,
                                       {.kind = StoreCallKind::Look, .names = "packages"},
                                       {.kind = StoreCallKind::Look, .names = "received"},
                                       {.kind = StoreCallKind::Look, .names = "incoming"}});
}

PlannedCallsBuilder& PlannedCallsBuilder::takesTheLock() {
    return endsWith(
        "store.busy",
        {{.kind = StoreCallKind::TakeLock, .names = "lock", .tries = StoreLimits::kLockTries}});
}

PlannedCallsBuilder& PlannedCallsBuilder::readsTheIndex(usize times) {
    for (usize time = 0; time < times; ++time) {
        endsWith("store.index-unreadable",
                 {kListRoot,
                  {.kind = StoreCallKind::Open, .names = "index.json"},
                  {.kind = StoreCallKind::Read, .names = "index.json", .tries = kTriesToTheEnd}});
    }
    return *this;
}

PlannedCallsBuilder& PlannedCallsBuilder::opensASettledStore() {
    return judgesTheRoot()
        .takesTheLock()
        .judgesTheRoot()
        .readsTheIndex(1)
        .endsWith("store.lock-moved", {kCompareLock})
        .goesOnAfter({kListRoot,
                      {.kind = StoreCallKind::List, .names = "incoming"},
                      kListPackages,
                      kListReceived})
        .keepsTheEarlierList();
}

PlannedCallsBuilder& PlannedCallsBuilder::publishes() {
    return endsWith("store.lock-moved", {kCompareLock})
        .endsWith("store.unwritable", {kListRoot})
        .writes("index.json");
}

PlannedCallsBuilder& PlannedCallsBuilder::keepsTheDamagedList() {
    return endsWith("store.lock-moved", {kCompareLock})
        .goesOnAfter({kListRoot, {.kind = StoreCallKind::Look, .names = "index.json.damaged"}})
        .goesOnAfter(writingOf("index.json.damaged"))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
}

PlannedCallsBuilder& PlannedCallsBuilder::keepsTheEarlierList() {
    return goesOnAfter({kListRoot,
                        kCompareLock,
                        kListRoot,
                        {.kind = StoreCallKind::Look, .names = "index.json.previous"}})
        .goesOnAfter(writingOf("index.json.previous"))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
}

PlannedCallsBuilder& PlannedCallsBuilder::moves(std::string_view name,
                                                const std::vector<PlannedCall>& madeFirst) {
    goesOnAfter({kCompareLock, {.kind = StoreCallKind::Look, .names = "received"}});
    goesOnAfter(madeFirst);
    return goesOnAfter({{.kind = StoreCallKind::MoveToFreeName,
                         .names = std::format("packages/{0} > received/{0}", name)},
                        {.kind = StoreCallKind::FlushFolder, .names = "received"},
                        {.kind = StoreCallKind::FlushFolder, .names = "packages"}});
}

std::vector<PlannedCall> PlannedCallsBuilder::writingOf(std::string_view name) {
    const std::string pending =
        name == "index.json.previous" ? "index.json.previous.new" : "index.json.new";
    return {{.kind = StoreCallKind::Create, .names = pending},
            {.kind = StoreCallKind::Write, .names = pending},
            {.kind = StoreCallKind::Flush, .names = pending},
            {.kind = StoreCallKind::Close, .names = pending},
            {.kind = StoreCallKind::Replace, .names = std::format("{} > {}", pending, name)}};
}

std::vector<PlannedCall> PlannedCallsBuilder::hashOf(const std::string& name) {
    return {{.kind = StoreCallKind::Open, .names = name},
            {.kind = StoreCallKind::Read, .names = name, .tries = kTriesToTheEnd},
            {.kind = StoreCallKind::Read, .names = name, .tries = kTriesToTheEnd}};
}

PlannedCallsBuilder& PlannedCallsBuilder::writes(std::string_view name) {
    return endsWith("store.unwritable", writingOf(name))
        .goesOnAfter({{.kind = StoreCallKind::FlushFolder, .names = "."}});
}

PlannedCallsBuilder& PlannedCallsBuilder::add(const std::vector<PlannedCall>& calls,
                                              const PlannedRefusalEnd& refused) {
    for (const PlannedCall& call : calls) {
        m_calls.push_back(call);
        m_calls.back().refused = refused;
    }
    return *this;
}

} // namespace gdl::test
