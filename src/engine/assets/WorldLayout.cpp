#include "engine/assets/WorldLayout.h"

#include <array>
#include <cmath>
#include <exception>
#include <limits>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "engine/assets/ParticleTemplateJson.h"
#include "engine/core/Error.h"
#include "engine/core/Log.h"
#include "engine/core/Strings.h"
#include "engine/core/Types.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

namespace gdl {

namespace {

using Json = nlohmann::json;

constexpr std::array<std::string_view, static_cast<usize>(LocatorKind::Count)> kKindNames{
    "none", "cameraStart", "cameraGame", "cameraAttractStart", "cameraAttract", "milestone",
    "boss", "start",       "sentry",     "triggerCamera",      "event"};

Vec3 readVec3(const Json& array) {
    if (!array.is_array() || array.size() != 3) {
        throw FormatError("world layout: expected three numbers");
    }
    return Vec3{array.at(0).get<f32>(), array.at(1).get<f32>(), array.at(2).get<f32>()};
}

} // namespace

std::string_view locatorKindName(LocatorKind kind) {
    const auto index = static_cast<usize>(kind);
    return index < kKindNames.size() ? kKindNames[index] : std::string_view{};
}

std::optional<LocatorKind> locatorKindFromName(std::string_view name) {
    for (usize i = 0; i < kKindNames.size(); ++i) {
        if (kKindNames[i] == name) {
            return static_cast<LocatorKind>(i);
        }
    }
    return std::nullopt;
}

WorldLayout WorldLayout::fromDecoded(std::vector<WorldObject> objects,
                                     std::vector<WorldLocator> locators, Vec3 minBounds,
                                     Vec3 maxBounds) {
    const auto finite = [](const Vec3& value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    if (!finite(minBounds) || !finite(maxBounds) || minBounds.x > maxBounds.x ||
        minBounds.y > maxBounds.y || minBounds.z > maxBounds.z ||
        objects.size() > static_cast<usize>(std::numeric_limits<s32>::max())) {
        throw FormatError("decoded world has invalid bounds or object count");
    }
    const auto validIndex = [&](s32 index) {
        return index == -1 || (index >= 0 && static_cast<usize>(index) < objects.size());
    };
    for (auto& object : objects) {
        if (!finite(object.position) || !std::isfinite(object.radius) || object.radius < 0 ||
            !validIndex(object.next) || !validIndex(object.child)) {
            throw FormatError("decoded world has invalid object metadata");
        }
        object.parent = -1;
    }
    // Each object can occur in only one parent's child list. This also catches
    // cycles within a child list before resolving any world-space positions.
    for (usize parent = 0; parent < objects.size(); ++parent) {
        for (s32 child = objects[parent].child; child >= 0;
             child = objects[static_cast<usize>(child)].next) {
            auto& object = objects[static_cast<usize>(child)];
            if (static_cast<usize>(child) == parent || object.parent >= 0) {
                throw FormatError("decoded world has repeated or cyclic children");
            }
            object.parent = static_cast<s32>(parent);
        }
    }
    // Validate both graphs in linear time: nested parent cycles and sibling
    // cycles among roots are not necessarily encountered by the child lists.
    const auto acyclic = [&](bool parents) {
        std::vector<u8> state(objects.size(), 0);
        for (usize index = 0; index < objects.size(); ++index) {
            auto at = static_cast<s32>(index);
            while (at >= 0 && state[static_cast<usize>(at)] == 0) {
                const auto slot = static_cast<usize>(at);
                state[slot] = 1;
                at = parents ? objects[slot].parent : objects[slot].next;
            }
            if (at >= 0 && state[static_cast<usize>(at)] == 1) {
                throw FormatError("decoded world has a cyclic hierarchy");
            }
            at = static_cast<s32>(index);
            while (at >= 0 && state[static_cast<usize>(at)] == 1) {
                const auto slot = static_cast<usize>(at);
                state[slot] = 2;
                at = parents ? objects[slot].parent : objects[slot].next;
            }
        }
    };
    acyclic(true);
    acyclic(false);
    for (const auto& locator : locators) {
        if (locator.kind >= LocatorKind::Count || !finite(locator.position) ||
            !finite(locator.rotation)) {
            throw FormatError("decoded world has an invalid locator");
        }
    }
    WorldLayout result;
    result.m_objects = std::move(objects);
    result.m_locators = std::move(locators);
    result.m_minBounds = minBounds;
    result.m_maxBounds = maxBounds;
    return result;
}

ItemInfo readItemInfo(const Json& entry) {
    ItemInfo info;
    info.type = entry.value("type", 0);
    info.subtype = entry.value("subtype", 0);
    info.name = normalizeAssetName(entry.value("name", std::string{}));
    info.radius = entry.value("radius", 0.0f);
    info.height = entry.value("height", 0.0f);
    info.xSize = entry.value("xSize", 0.0f);
    info.zSize = entry.value("zSize", 0.0f);
    info.collisionType = entry.value("collisionType", 0);
    info.collisionFlags = entry.value("collisionFlags", 0U);
    info.choices = entry.value("choices", std::vector<s32>{});
    if (entry.contains("collisionOffset")) {
        info.collisionOffset = readVec3(entry.at("collisionOffset"));
    }
    info.objectFlags = entry.value("objectFlags", 0U);
    info.properties = entry.value("properties", 0U);
    info.value = entry.value("value", 0);
    info.armor = entry.value("armor", 0);
    info.hitPoints = entry.value("hitPoints", 0);
    info.activeType = entry.value("activeType", 0);
    info.activeOff = entry.value("activeOff", 0);
    info.activeOn = entry.value("activeOn", 0);
    return info;
}

ItemInstance readItemInstance(const Json& entry) {
    ItemInstance instance;
    instance.info = entry.value("info", -1);
    instance.minPlayers = entry.value("minPlayers", 0);
    instance.flags = entry.value("flags", 0U);
    instance.name = normalizeAssetName(entry.value("name", std::string{}));
    instance.position = readVec3(entry.at("position"));
    if (entry.contains("rotation")) {
        instance.rotation = readVec3(entry.at("rotation"));
    }
    if (entry.contains("collision")) {
        for (const Json& surface : entry.at("collision")) {
            ItemCollisionTriangle triangle;
            triangle.normal = readVec3(surface.at("normal"));
            const auto& vertices = surface.at("vertices");
            if (!vertices.is_array() || vertices.size() != triangle.vertices.size()) {
                throw FormatError("item collision: expected three vertices");
            }
            for (usize i = 0; i < triangle.vertices.size(); ++i) {
                triangle.vertices[i] = readVec3(vertices.at(i));
            }
            instance.collision.push_back(triangle);
        }
    }
    const auto params = entry.value("params", std::vector<u32>{});
    for (usize i = 0; i < instance.params.size() && i < params.size(); ++i) {
        instance.params[i] = static_cast<u8>(params[i]);
    }
    return instance;
}

bool WorldLayout::load(const std::filesystem::path& directory) {
    m_objects.clear();
    m_locators.clear();
    m_animations.clear();
    m_particles.clear();
    m_itemInfos.clear();
    m_itemInstances.clear();
    m_minBounds = Vec3{0};
    m_maxBounds = Vec3{0};
    if (const auto native = AssetLocator(directory).find("worlds.ps2")) {
        return loadNative(*native);
    }
    const std::filesystem::path file = directory / "world.json";
    try {
        const Json root = Json::parse(readTextFile(file), nullptr, true, true);
        if (root.contains("bounds")) {
            m_minBounds = readVec3(root.at("bounds").at("min"));
            m_maxBounds = readVec3(root.at("bounds").at("max"));
        }
        for (const Json& entry : root.at("objects")) {
            WorldObject object;
            object.name = entry.at("name").get<std::string>();
            object.position = readVec3(entry.at("position"));
            object.flags = WorldObject::levelStartFlags(entry.value("flags", 0U));
            object.objectFlags = entry.value("objectFlags", 0U);
            object.noCollision = entry.value("noCollision", false);
            object.next = entry.value("next", -1);
            object.child = entry.value("child", -1);
            object.radius = entry.value("radius", 0.0f);
            m_objects.push_back(std::move(object));
        }
        if (root.contains("animations") && root.at("animations").is_array()) {
            for (const Json& entry : root.at("animations")) {
                WorldAnimation animation;
                animation.object = entry.value("object", -1);
                animation.frames = entry.value("frames", 0);
                animation.state = entry.value("state", 0U);
                animation.start = entry.value("start", 0.0f);
                const Json& track = entry.at("track");
                animation.track.flags = static_cast<u16>(track.value("flags", 0U));
                animation.track.frames = track.value("frames", std::vector<u16>{});
                animation.track.values = track.value("values", std::vector<f32>{});
                if (animation.object < 0 ||
                    static_cast<usize>(animation.object) >= m_objects.size() ||
                    animation.track.frames.empty() ||
                    animation.track.values.size() !=
                        animation.track.frames.size() * animation.track.channelCount()) {
                    throw std::runtime_error("an animation names no object or has broken keys");
                }
                m_animations.push_back(std::move(animation));
            }
        }
        if (root.contains("particles") && root.at("particles").is_array()) {
            for (const Json& entry : root.at("particles")) {
                m_particles.push_back(readParticleTemplate(entry));
            }
        }
        if (root.contains("itemInfos") && root.at("itemInfos").is_array()) {
            for (const Json& entry : root.at("itemInfos")) {
                m_itemInfos.push_back(readItemInfo(entry));
            }
        }
        if (root.contains("itemInstances") && root.at("itemInstances").is_array()) {
            for (const Json& entry : root.at("itemInstances")) {
                m_itemInstances.push_back(readItemInstance(entry));
            }
        }
        if (root.contains("locators")) {
            for (const Json& entry : root.at("locators")) {
                WorldLocator locator;
                const auto kind = locatorKindFromName(entry.value("type", "none"));
                locator.kind = kind.value_or(LocatorKind::None);
                locator.delay = entry.value("delay", 0U);
                locator.next = entry.value("next", 0U);
                locator.position = readVec3(entry.at("position"));
                locator.rotation = readVec3(entry.at("rotation"));
                m_locators.push_back(locator);
            }
        }
    } catch (const std::exception& e) {
        log::warn("World layout {}: {}", paths::utf8(file), e.what());
        m_objects.clear();
        m_locators.clear();
        m_animations.clear();
        m_particles.clear();
        m_itemInfos.clear();
        m_itemInstances.clear();
        return false;
    }
    resolveParents();
    return !m_objects.empty();
}

const ParticleTemplate* WorldLayout::findParticleTemplate(char id) const {
    for (const ParticleTemplate& particle : m_particles) {
        if (particle.id == id) {
            return &particle;
        }
    }
    return nullptr;
}

/** Every object's children are the sibling list its `child` starts. */
void WorldLayout::resolveParents() {
    const auto count = static_cast<s32>(m_objects.size());
    for (s32 i = 0; i < count; ++i) {
        s32 child = m_objects[static_cast<usize>(i)].child;
        for (s32 guard = 0; child >= 0 && child < count && guard < count; ++guard) {
            WorldObject& object = m_objects[static_cast<usize>(child)];
            if (object.parent >= 0) {
                break; // already claimed: a malformed list
            }
            object.parent = i;
            child = object.next;
        }
    }
}

const WorldLocator* WorldLayout::findLocator(LocatorKind kind, u32 next) const {
    for (const WorldLocator& locator : m_locators) {
        if (locator.kind == kind && locator.next == next) {
            return &locator;
        }
    }
    return nullptr;
}

Vec3 WorldLayout::worldPosition(usize index) const {
    Vec3 position{0.0f, 0.0f, 0.0f};
    auto current = static_cast<s32>(index);
    for (usize guard = 0;
         current >= 0 && static_cast<usize>(current) < m_objects.size() && guard < m_objects.size();
         ++guard) {
        const WorldObject& object = m_objects[static_cast<usize>(current)];
        position += object.position;
        current = object.parent;
    }
    return position;
}

} // namespace gdl
