#pragma once

#include <optional>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/level/ItemFigure.h"

namespace gdl::game {
/** Rest-pose fallback for items authored at an animated floor's other endpoint. */
std::optional<WorldCollision> itemSupportWorld(const WorldLayout& layout,
                                               const WorldCollision* collision);

/** AddItemSub's floor probe, preferring the initialized world over the rest-pose fallback. */
const WorldCollision* itemSupportAt(const Vec3& position, const WorldCollision* current,
                                    const WorldCollision* authored);

/** Where AddItemSub sets an item placed at `authored` (0x800641A8-0x800641CC): a tenth above
 * the floor FloorPos finds from four above to ten below at radius one, or, where it finds none,
 * a tenth above the authored height, FloorPos answering a miss with the height it was given
 * (0x8000D49C). */
struct ItemRest {
    f32 y = 0;
    std::optional<FloorHit> floor; ///< what FloorPos found; none out of its reach
};
ItemRest itemRestAt(const WorldCollision& collision, const Vec3& authored);
/** The same rest by FloorPos's own ranking (flags 0x10, 0x8000D3D4-0x8000D464): of the faces
 * its sphere crosses from four above to ten below, the highest; an edge within reach only
 * failing a face (WorldCollision::FloorRank::CrossingFirst). Generators and scenery stand by
 * it; itemRestAt keeps the port's nearest-height choice for the other items. */
ItemRest floorPosRest(const WorldCollision& collision, const Vec3& authored);

/** The same floor-local placement drives an item's figure and collision during gameplay
 * and camera-only updates. Collision flag 1 deliberately forbids floor placement. */
class ItemSupport {
public:
    /** Where an item comes to rest: itemRestAt, or floorPosRest for the items that stand by it. */
    using RestRule = ItemRest (*)(const WorldCollision&, const Vec3&);
    /** Binds the item to the moving floor `rest` sets it on, at the height it sets. */
    void bind(const ItemInstance& instance, const ItemInfo& info, const WorldCollision* authored,
              const ItemFigure& figure, const Obstacle& box,
              const WorldCollision* current = nullptr, RestRule rest = itemRestAt);
    void sync(const WorldCollision* collision, ItemFigure& figure, Obstacle& box);
    s32 object() const { return m_object; }
    bool operator==(const ItemSupport&) const = default;

private:
    template <class Visitor>
    friend void visitNativeState(Visitor& visitor, const ItemSupport& value) {
        const auto& [object, local, boxOffset, boxYaw] = value;
        visitor.values(object, local, boxOffset, boxYaw);
    }
    s32 m_object = -1;
    Mat4 m_local{1};
    Vec3 m_boxOffset{0};
    f32 m_boxYaw = 0;
};
} // namespace gdl::game
