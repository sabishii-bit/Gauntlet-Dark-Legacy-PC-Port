#pragma once

#include <optional>
#include <string_view>
#include <variant>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/core/Expected.h"

namespace gdl {

struct PackageOrderRequest {
    std::string_view package;
    std::optional<std::string_view> neighbour = std::nullopt;
};

struct OrderedPackage {
    PackageId id;
    bool changed = false;

    bool operator==(const OrderedPackage&) const = default;
};

struct PackageOrderRefusal {
    std::variant<EntryWordRefusal, PublishRefusal> reason;
    bool isAboutTheNeighbour = false;

    bool operator==(const PackageOrderRefusal&) const = default;
};

class PackageOrderCommand {
public:
    explicit PackageOrderCommand(OpenStore& store) noexcept : m_store(store) {}

    Expected<OrderedPackage, PackageOrderRefusal> execute(const PackageOrderRequest& request) const;

private:
    OpenStore& m_store;
};

} // namespace gdl
