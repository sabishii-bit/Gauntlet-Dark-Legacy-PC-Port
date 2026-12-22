#include "expansions/shared/scenes/LegendsTraversal.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "engine/core/Error.h"
#include "engine/core/Types.h"

#include "game/players/CursorAim.h"

namespace gdl::game {
namespace {
constexpr f32 kStartProbe = 12.0f;
constexpr f32 kN64PlayerProbeRadius = 1.2f;
constexpr f32 kNormalEpsilon = 0.0001f;
constexpr f32 kLostMargin = 10.0f;
constexpr usize kMaxTriangles = 1'000'000;
constexpr u64 kMaxGridCells = 1'000'000;
constexpr u64 kMaxCellReferences = 8'000'000;
}

void LegendsTraversal::open(const formats::LegendsMap& map, s32 player, const CharacterSave& save,
                            const ClassStats* stats,
                            const std::optional<formats::LegendsMapStart>& arrival) {
    if (player < 0 || player >= 4 || save.character < 0 || save.character >= kClassCount) {
        throw FormatError("Legends traversal: invalid character");
    }
    std::vector<CollisionTriangle> triangles;
    if (map.collision.size() > kMaxTriangles) {
        throw FormatError("Legends traversal: collision budget exceeded");
    }
    triangles.reserve(map.collision.size());

    const bool n64 = std::ranges::any_of(map.objects, [](const auto& object) {
        return object.hasNativeDrawState && !object.dreamcastDrawState;
    });
    Vec3 low{WorldCollision::kCoordinateLimit};
    Vec3 high{-WorldCollision::kCoordinateLimit};
    for (const auto& source : map.collision) {
        if (!WorldCollision::inBounds(source.normal) ||
            glm::length(source.normal) < kNormalEpsilon || source.owner < -1) {
            throw FormatError("Legends traversal: invalid collision normal or owner");
        }
        for (const auto& vertex : source.vertices) {
            if (!WorldCollision::inBounds(vertex)) {
                throw FormatError("Legends traversal: invalid collision vertex");
            }
        }
        if (!source.floor && !source.wall) {
            continue;
        }
        const Vec3 normal = glm::normalize(source.normal);
        for (const auto& vertex : source.vertices) {
            low = glm::min(low, vertex);
            high = glm::max(high, vertex);
        }

        u32 queries = (source.floor ? 4U : 0U) | (source.wall ? 2U : 0U);
        if (n64 && source.wall) {
            if ((source.flags & 0x220U) == 0x200U) {
                queries = (queries & ~2U) | 0x100U;
            }
            queries |= 0x40U;
        }
        if (source.floor && normal.y >= WorldCollision::kFloorNormalY && normal.y < 0.999f) {
            queries |= PlayerActor::kSlopedFloor;
        }
        triangles.push_back({normal, source.vertices, source.owner, queries});
    }
    if (triangles.empty()) {
        throw FormatError("Legends traversal: no decoded native collision");
    }
    const auto columns =
        static_cast<u64>(std::ceil((high.x - low.x) / WorldCollision::kCellSize)) + 1;
    const auto rows = static_cast<u64>(std::ceil((high.z - low.z) / WorldCollision::kCellSize)) + 1;
    if (columns * rows > kMaxGridCells) {
        throw FormatError("Legends traversal: collision grid exceeds budget");
    }
    u64 references = 0;
    for (const auto& triangle : triangles) {
        const auto& v = triangle.vertices;
        const Vec3 minimum = glm::min(glm::min(v[0], v[1]), v[2]);
        const Vec3 maximum = glm::max(glm::max(v[0], v[1]), v[2]);

        const u64 width =
            static_cast<u64>(std::ceil((maximum.x - minimum.x) / WorldCollision::kCellSize)) + 2;
        const u64 depth =
            static_cast<u64>(std::ceil((maximum.z - minimum.z) / WorldCollision::kCellSize)) + 2;
        references += width * depth;
        if (references > kMaxCellReferences) {
            throw FormatError("Legends traversal: collision index references exceed budget");
        }
    }
    WorldCollision collision;
    collision.build(std::move(triangles), {},
                    n64 ? std::optional{kN64PlayerProbeRadius} : std::nullopt);
    PlayerActor actor;
    actor.spawn(player, save, stats, Vec3{0}, 0);
    const auto standingPoint = [&](const Vec3& requested) -> std::optional<Vec3> {
        const auto floor = collision.floorAt(requested, PlayerActor::kStepUp, kStartProbe);
        if (!floor) {
            return {};
        }
        const Vec3 feet{requested.x, floor->y, requested.z};
        const Vec3 centre = feet + (actor.followPoint() - actor.position()) +
                            Vec3{0, PlayerActor::kWallSphereLift, 0};
        const auto radius = collision.playerProbeRadius(actor.reach());
        if (glm::distance(collision.resolveSphere(centre, radius), centre) > 0.01f) {
            return {};
        }
        return feet;
    };
    std::optional<Vec3> start;
    f32 facing = 0;
    bool authored = false;
    const auto stand = [&](const formats::LegendsMapStart& marker) {
        if (!WorldCollision::inBounds(marker.position) || !std::isfinite(marker.facingRadians)) {
            throw FormatError("Legends traversal: invalid start marker");
        }
        if (const auto point = standingPoint(marker.position)) {
            start = point;
            facing = marker.facingRadians;
            authored = true;
        }
        return authored;
    };
    if (!arrival || !stand(*arrival)) {
        for (const auto& marker : map.starts) {
            if (stand(marker)) {
                break;
            }
        }
    }
    if (!start) {
        for (const auto& triangle : map.collision) {
            if (!triangle.floor || triangle.normal.y < WorldCollision::kFloorNormalY) {
                continue;
            }
            const Vec3 centre =
                (triangle.vertices[0] + triangle.vertices[1] + triangle.vertices[2]) / 3.0f;
            if (const auto point = standingPoint(centre)) {
                start = point;
                break;
            }
        }
    }
    if (!start) {
        throw FormatError("Legends traversal: no safe floor at an entrance or collision face");
    }
    actor.spawn(player, save, stats, *start, facing);
    actor.settle(collision);
    m_collision = std::move(collision);
    m_actor = std::move(actor);
    m_start = *start;
    m_authoredStart = authored;
}

void LegendsTraversal::step(const MoveInput& input, f32 cameraYaw, f32 seconds,
                            const std::optional<Vec3>& aim, bool freeMove) {
    if (!std::isfinite(seconds) || seconds <= 0 || seconds > 0.1f || !std::isfinite(cameraYaw)) {
        return;
    }
    MoveInput move = input;
    const bool aiming = aim && WorldCollision::inBounds(*aim) && glm::length(*aim) > kNormalEpsilon;
    if (aiming) {
        const Vec3 target = m_actor.position() + *aim;
        m_actor.faceToward(target);
        if (!freeMove) {
            move = cursorRelativeMove(move, m_actor.position(), target, cameraYaw);
        }
    }
    m_actor.clearWallContacts();
    const PlayerActor before = m_actor;
    m_actor.update(move, cameraYaw, seconds, &m_collision, 1.0f, aiming);
    const Vec2 displacement{m_actor.position().x - before.position().x,
                            m_actor.position().z - before.position().z};
    const Vec2 requested{m_actor.stepAim().x - before.position().x,
                         m_actor.stepAim().z - before.position().z};

    constexpr f32 kMargin = 0.001f;
    if (glm::length(displacement) > glm::length(requested) + kMargin ||
        glm::dot(displacement, requested) < -kMargin * glm::length(requested)) {
        const f32 facing = m_actor.yaw();
        m_actor = before;
        m_actor.turnTo(facing);
        m_actor.update({}, cameraYaw, seconds, &m_collision, 1.0f, true);
    }
    m_actor.fall(seconds, m_collision);
    if (!WorldCollision::inBounds(m_actor.position()) ||
        m_actor.position().y < m_collision.lowest() - kLostMargin) {
        m_actor.place(m_start);
        m_actor.settle(m_collision);
    }
}

bool LegendsTraversal::correctSceneryStep(const PlayerActor& before, const Vec3& correctedPosition,
                                          f32 seconds) {
    return m_actor.correctSceneryStep(before, correctedPosition, seconds, m_collision);
}
}
