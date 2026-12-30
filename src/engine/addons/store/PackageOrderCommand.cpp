#include "engine/addons/store/PackageOrderCommand.h"

#include <algorithm>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

std::vector<usize> liveOrderAfterMove(std::span<const StoreEntry> entries, usize moved,
                                      std::optional<usize> neighbour) {
    std::vector<usize> order;
    for (usize place = 0; place < entries.size(); ++place) {
        if (entries[place].removing) {
            continue;
        }
        if (place == neighbour) {
            order.push_back(moved);
        }
        if (place != moved) {
            order.push_back(place);
        }
    }
    if (!neighbour) {
        order.push_back(moved);
    }
    return order;
}

std::vector<StoreEntry> liveEntriesIn(std::span<const usize> order,
                                      std::span<const StoreEntry> entries) {
    std::vector<StoreEntry> ordered(entries.begin(), entries.end());
    auto next = order.begin();
    for (StoreEntry& entry : ordered) {
        if (!entry.removing) {
            entry = entries[*next];
            ++next;
        }
    }
    return ordered;
}

} // namespace

Expected<OrderedPackage, PackageOrderRefusal>
PackageOrderCommand::execute(const PackageOrderRequest& request) const {
    StoreIndexMemento wanted = m_store.index();
    const EntryPlace moved =
        StoreEntryWordAdapter::fromPackageOrAddonId(wanted.entries, request.package);
    if (!moved) {
        return Unexpected(PackageOrderRefusal{.reason = moved.error()});
    }
    std::optional<usize> neighbour;
    if (request.neighbour) {
        const EntryPlace found =
            StoreEntryWordAdapter::fromPackageOrAddonId(wanted.entries, *request.neighbour);
        if (!found) {
            return Unexpected(
                PackageOrderRefusal{.reason = found.error(), .isAboutTheNeighbour = true});
        }
        neighbour = *found;
    }
    const OrderedPackage ordered{.id = wanted.entries.at(*moved).id};
    const std::vector<usize> order = liveOrderAfterMove(wanted.entries, *moved, neighbour);
    if (std::ranges::is_sorted(order)) {
        return ordered;
    }
    wanted.entries = liveEntriesIn(order, wanted.entries);
    if (const std::optional<PublishRefusal> refusal = m_store.publish(std::move(wanted))) {
        return Unexpected(PackageOrderRefusal{.reason = *refusal});
    }
    return OrderedPackage{.id = ordered.id, .changed = true};
}

} // namespace gdl
