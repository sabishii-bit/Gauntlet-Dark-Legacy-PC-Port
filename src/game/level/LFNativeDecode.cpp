#include "game/level/LFNativeDecode.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include "engine/assets/WorldLayout.h"
#include "engine/io/ByteReader.h"
#include "formats/AnimationTree.h"
#include "formats/GcTexture.h"
#include "formats/GeometryStream.h"
#include "formats/WorldDataWad.h"
#include "formats/WorldFile.h"
#include "game/level/LFAdmission.h"
#include "game/level/Rotators.h"

namespace gdl::game {
namespace {
using namespace formats;
using Bytes = std::span<const u8>;
using Failure = LFDecoderFailure;
constexpr usize kLevel = WorldDataFile::kLevelSize;
constexpr usize kHeader = 56;
constexpr usize kDirectory = 128;

void require(bool valid, Failure failure) {
    if (!valid) {
        throw failure;
    }
}

bool scalar(f32 value) {
    return std::abs(value) < 32768;
}

bool vector(Vec3 value) {
    return scalar(value.x) && scalar(value.y) && scalar(value.z);
}

bool sameRange(Bytes a, Bytes b, usize start, usize count) {
    return start <= a.size() && start <= b.size() && count <= a.size() - start &&
           count <= b.size() - start && std::ranges::equal(a.subspan(start, count),
                                                          b.subspan(start, count));
}

}

bool validLFEnvironment(std::span<const u8> level) {
    // Offset 112 contains the fog mode and three packed BGR bytes.
    if (level.size() != kLevel || level[112] > 3) {
        return false;
    }
    for (usize i = 116; i < kLevel; i += 4) {
        if ((i < 140 || i >= 236) && !scalar(std::bit_cast<f32>(readU32LE(level, i)))) {
            return false;
        }
    }
    return true;
}

namespace {
// Every verified revision-one WAD has eight entries ending in LEVL and WRLD.
// Anchor offsets on that trusted directory, never an offset inside the export.
bool descriptor(Bytes wad, Bytes source, usize index, bool added) {
    if (source.size() < kDirectory + kHeader || wad.size() < kDirectory + kHeader) {
        return false;
    }
    const auto original = source.last(kDirectory);
    const usize start = readU32LE(original, 100);
    const usize oldCount = readU32LE(original, 104);
    const usize table = wad.size() - kDirectory;
    if (table < kHeader || start > table - kHeader || (((table - kHeader - start) % kLevel) != 0u) ||
        start + oldCount * kLevel + kHeader + kDirectory != source.size() ||
        table != readU32LE(wad, 0) || !sameRange(wad, source, 4, start - 4)) {
        return false;
    }
    const usize count = (table - kHeader - start) / kLevel;
    if (index >= count || count > 32767) {
        return false;
    }
    const auto header = wad.subspan(table - kHeader, kHeader);
    const auto old = source.subspan(start + oldCount * kLevel, kHeader);
    const auto dirs = wad.last(kDirectory);
    if (added) {
        if (!sameRange(dirs, original, 0, 104) || readU32LE(dirs, 104) != count ||
            !sameRange(dirs, original, 108, 8) || readU32LE(dirs, 116) != table - kHeader ||
            !sameRange(dirs, original, 120, 8) || readU32LE(header, 0) != 14 ||
            !sameRange(header, old, 4, 20) || readU16LE(header, 24) != count ||
            !sameRange(header, old, 26, 30)) {
            return false;
        }
    } else if (oldCount != count || !std::ranges::equal(header, old) ||
               !std::ranges::equal(dirs, original)) {
        return false;
    }
    for (usize n = 0; n < count; ++n) {
        const auto row = wad.subspan(start + n * kLevel, kLevel);
        if (!validLFEnvironment(row)) {
            return false;
        }
        if (!added) {
            const auto ref = source.subspan(start + n * kLevel, kLevel);
            if (!sameRange(row, ref, 0, 112) || !sameRange(row, ref, 140, 96)) {
                return false;
            }
            continue;
        }
        // An ordinary new level can change its name, title and environment,
        // drop its movie, boss, map and unique rewards. All other selectors
        // must come from one actual level in this same WAD.
        bool match = false;
        for (usize j = 0; j < oldCount; ++j) {
            const auto ref = source.subspan(start + j * kLevel, kLevel);
            if (readU32LE(row, 0) == (readU32LE(ref, 0) & ~4U) &&
                sameRange(row, ref, 4, 4) && sameRange(row, ref, 12, 8) &&
                sameRange(row, ref, 36, 16) && sameRange(row, ref, 72, 20) &&
                sameRange(row, ref, 94, 18) && sameRange(row, ref, 140, 4) &&
                sameRange(row, ref, 148, 88)) {
                match = true;
                break;
            }
        }
        if (!match) {
            return false;
        }
    }
    const auto parsed = WorldDataFile::parse(wad);
    if (parsed.levels.size() != count) {
        return false;
    }
    return !added || std::ranges::all_of(parsed.levels, [](const auto& row) {
        return !row.rune && !row.legend && row.bossType == -1 && row.movie.empty() &&
               row.mapIndex == -1 && !row.name.empty() &&
               std::ranges::all_of(row.name, [](char ch) {
                   return (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
               });
    });
}

struct Budget {
    u64 pixels = 0;
    u64 mesh = 0;
    u64 keys = 0;
    u64 sprites = 0;
};

void track(Budget& budget, const NodeTrack& keys) {
    budget.keys += keys.values.size();
    require(budget.keys <= 16'777'216 && std::ranges::is_sorted(keys.frames) &&
            keys.values.size() == keys.frames.size() * keys.channelCount() &&
            std::ranges::all_of(keys.values, scalar), Failure::Motion);
}

void particles(Budget& budget, const std::vector<ParticleTemplateRecord>& templates) {
    for (const auto& p : templates) {
        budget.sprites += static_cast<u64>(std::max(0, p.maxParticles));
        require(budget.sprites <= 1'048'576 && vector(p.direction) && vector(p.volume) &&
                std::ranges::all_of(p.emitterLife, scalar) && std::ranges::all_of(p.particleLife, scalar) &&
                std::ranges::all_of(p.rate, scalar) && std::ranges::all_of(p.width, scalar) &&
                scalar(p.angle) && scalar(p.rateRandom) && scalar(p.speed) && scalar(p.gravity) &&
                scalar(p.drag) && scalar(p.delay), Failure::Motion);
    }
}

void animation(Budget& budget, Bytes bytes) {
    const auto data = AnimationFile::parse(bytes);
    particles(budget, data.particles);
    for (const auto& tree : data.trees) {
        for (const auto& node : tree.nodes) {
            // Tower item trees park dormant rune nodes at Y ~= -41580.
            // This is a local rig translation, not a world-space actor placement.
            require(std::abs(node.position.x) < 65536 && std::abs(node.position.y) < 65536 &&
                    std::abs(node.position.z) < 65536 && vector(node.direction), Failure::Motion);
            auto next = node.parent;
            usize depth = 0;
            while (next != -1) {
                require(next >= 0 && static_cast<usize>(next) < tree.nodes.size() &&
                        ++depth <= 256, Failure::Motion);
                next = tree.nodes[static_cast<usize>(next)].parent;
            }
        }
        for (const auto& sequence : tree.sequences) {
            for (const auto& key : sequence.tracks) {
                track(budget, key);
            }
        }
    }
}

void models(Budget& budget, Bytes objects, Bytes pixels, Failure failure,
            std::span<const std::string_view> decorations = {}) {
    const auto archive = ModelArchive::parse(objects);
    const auto& images = archive.bitmaps();
    for (usize i = 0; i < images.size(); ++i) {
        const auto& b = images[i];
        // A frame set may have aliases at the end of an archive. They refer
        // to the same pixels as the earlier set, not the next N table entries.
        if ((b.flags & (bitmap_flags::kExternal | bitmap_flags::kInvalid)) != 0) {
            continue;
        }
        require(b.frameCount <= images.size(), failure);
        if ((b.width == 0u) && (b.height == 0u)) {
            continue;
        }
        require((b.width != 0u) && (b.height != 0u) && b.width <= 4096 && b.height <= 4096, failure);
        const auto size = bitmapDataSize(b);
        budget.pixels += u64{4} * b.width * b.height;
        require((size != 0u) && b.dataOffset <= pixels.size() && size <= pixels.size() - b.dataOffset &&
                budget.pixels <= 512ULL * 1024 * 1024, failure);
        const auto decoded = decodeGcTexture(b, pixels);
        require(decoded.width == b.width && decoded.height == b.height, failure);
    }
    for (const auto& def : archive.bitmapDefs()) {
        require(def.textureIndex < images.size(), failure);
    }
    for (const auto& def : archive.objectDefs()) {
        require(def.objectIndex >= 0 && static_cast<usize>(def.objectIndex) < archive.objects().size(),
                failure);
    }
    for (const auto name : decorations) {
        const auto id = archive.findObject(name);
        require(id && !archive.objects()[*id].subObjects.empty(), Failure::Rotator);
    }
    for (const auto& obj : archive.objects()) {
        require(obj.boundingRadius >= 0 && scalar(obj.boundingRadius), failure);
        Mesh mesh;
        for (const auto& part : obj.subObjects) {
            require(part.textureIndex < images.size() &&
                    ((part.lightmapIndex == 0u) || part.lightmapIndex < images.size()), failure);
            decodeGeometryStream(part.geometry, part.textureIndex, part.lightmapIndex, mesh);
        }
        budget.mesh += mesh.vertices.size() * sizeof(MeshVertex) + mesh.triangleCount() * 12;
        require(budget.mesh <= 512ULL * 1024 * 1024, failure);
        for (const auto& vertex : mesh.vertices) {
            require(vector(vertex.position) && vector(vertex.normal) &&
                    std::isfinite(vertex.uv.x) && std::isfinite(vertex.uv.y) &&
                    std::isfinite(vertex.lightmapUv.x) && std::isfinite(vertex.lightmapUv.y), failure);
        }
        for (const auto& part : mesh.parts) {
            for (const u32 i : part.indices) {
                require(i < mesh.vertices.size(), failure);
            }
        }
    }
}

void topology(Budget& budget, const WorldFile& world) {
    require(!world.objects.empty() && !world.collision.empty() && vector(world.minBounds) &&
            vector(world.maxBounds) && scalar(world.gridSize) &&
            world.objects.size() + world.collision.size() + world.locators.size() +
                world.itemInstances.size() <= 1'048'576, Failure::Topology);
    for (const auto& locator : world.locators) {
        require(vector(locator.position) && vector(locator.rotation), Failure::Topology);
    }
    for (const auto& face : world.collision) {
        require(vector(face.normal) && std::ranges::all_of(face.vertices, vector), Failure::Topology);
    }
    // Original levels contain both forward and backward sibling links.
    // Check unique ownership and visit every component without recursive descent.
    std::vector<bool> incoming(world.objects.size());
    for (const auto& obj : world.objects) {
        require(vector(obj.position) && scalar(obj.radius) && obj.radius >= 0 &&
                obj.collisionTriangleCount >= 0, Failure::Topology);
        if (obj.collisionTriangleCount != 0) {
            require(obj.collisionTriangleIndex >= 0 &&
                static_cast<usize>(obj.collisionTriangleIndex) +
                    static_cast<usize>(obj.collisionTriangleCount) <= world.collision.size(),
                Failure::Topology);
        }
        for (const auto link : {obj.nextIndex, obj.childIndex}) {
            if (link != -1) {
                const auto id = static_cast<usize>(link);
                require(link > 0 && id < incoming.size() && !incoming[id], Failure::Topology);
                incoming[id] = true;
            }
        }
    }
    std::vector<std::pair<usize, usize>> queue;
    for (usize i = 0; i < incoming.size(); ++i) {
        if (!incoming[i]) {
            queue.emplace_back(i, 0);
        }
    }
    for (usize i = 0; i < queue.size(); ++i) {
        const auto [id, depth] = queue[i];
        require(depth <= 256, Failure::Topology);
        const auto& obj = world.objects[id];
        if (obj.nextIndex >= 0) {
            queue.emplace_back(static_cast<usize>(obj.nextIndex), depth);
        }
        if (obj.childIndex >= 0) {
            queue.emplace_back(static_cast<usize>(obj.childIndex), depth + 1);
        }
    }
    require(queue.size() == world.objects.size(), Failure::Topology);
    for (const auto& motion : world.animations) {
        require(motion.objectIndex >= 0 && static_cast<usize>(motion.objectIndex) < world.objects.size() &&
                motion.frameCount > 0 && scalar(motion.startFrame), Failure::Motion);
        track(budget, motion.track);
    }
    particles(budget, world.particles);
}

using Definition = std::array<u8, ItemInfoRecord::kSize>;
using Params = std::array<u8, 12>;
struct Library {
    std::map<Definition, std::set<Params>> presets;
    std::set<Definition> portalTemplates;
};

Definition nativeTemplate(Definition def) {
    // Common value, armor, health and activation fields are signed 16-bit
    // authoring values. Choice lists use the same bytes as actual references.
    const auto type = readU32LE(def, 0);
    if (type == 0xffffffffU) {
        // Only active choices relocate. Compare all unused bytes with the donor.
        const auto count = std::min<usize>(readU32LE(def, 4), ItemInfoRecord::kMostChoices);
        std::fill_n(def.begin() + 8, 2 * count, u8{0});
    } else {
        std::fill_n(def.begin() + 64, 12, u8{0});
    }
    return def;
}

bool partySize(s32 players) {
    return (players >= 0 && players <= 4) || (players >= 11 && players <= 14);
}

Definition portalTemplate(Definition def) {
    // Cylinder dimensions and common defaults can change. Preserve shape,
    // collision flags, name, offsets and native properties.
    std::fill_n(def.begin() + 12, 8, u8{0});
    return nativeTemplate(def);
}

template <usize N> std::array<u8, N> copyOf(Bytes source, usize at) {
    require(at <= source.size() && source.size() - at >= N, Failure::Definition);
    std::array<u8, N> result{};
    std::ranges::copy(source.subspan(at, N), result.begin());
    return result;
}

Definition definition(Bytes file, usize i) {
    require(i < readU32LE(file, 72), Failure::Definition);
    return copyOf<ItemInfoRecord::kSize>(file, readU32LE(file, 76) + i * ItemInfoRecord::kSize);
}

Bytes itemRow(Bytes file, usize i) {
    require(i < readU32LE(file, 80), Failure::Definition);
    const usize at = readU32LE(file, 84) + i * ItemInstanceRecord::kSize;
    require(at <= file.size() && ItemInstanceRecord::kSize <= file.size() - at, Failure::Definition);
    return file.subspan(at, ItemInstanceRecord::kSize);
}

void donor(Library& library, Bytes file) {
    for (usize i = 0; i < readU32LE(file, 72); ++i) {
        const auto def = definition(file, i);
        library.presets.try_emplace(nativeTemplate(def));
        if (readU32LE(def, 0) == 9 && readU32LE(def, 4) == 0) {
            library.portalTemplates.insert(portalTemplate(def));
        }
    }
    for (usize i = 0; i < readU32LE(file, 80); ++i) {
        const auto row = itemRow(file, i);
        library.presets.at(nativeTemplate(definition(file, readU16LE(row, 0))))
            .insert(copyOf<12>(row, 48));
    }
}

// Exact little-endian definition from the editor's decorative spin writer.
// This is not a pressure pad. The position, target and signed speed belong to
// its instance. The limit, name and all reserved bytes remain zero.
constexpr Definition kSpin = [] {
    Definition bytes{};
    bytes[0] = ItemInfo::kRotator;
    bytes[8] = bytes[10] = 1;
    bytes[15] = 0x3f; // radius 0.5f
    bytes[19] = 0x40; // height 2.0f
    bytes[66] = bytes[67] = 0xff;
    bytes[70] = 16;
    return bytes;
}();

struct RotatingArt {
    usize count = 0;
    std::set<usize> occupied;
    std::vector<usize> targets;

    void add(Bytes row, const Definition& def) {
        const auto zero = [](u8 value) { return value == 0; };
        const auto speed = std::bit_cast<f32>(readU32LE(row, 52));
        require(def == kSpin && readU16LE(row, 2) == 0 && readU16LE(row, 4) == 0xffff &&
                std::ranges::all_of(row.subspan(6, 18), zero) &&
                std::ranges::all_of(row.subspan(36, 12), zero) && scalar(speed) &&
                readU32LE(row, 56) == 0, Failure::Rotator);
        targets.push_back(readU32LE(row, 48));
    }

    std::vector<std::string_view> check(const WorldFile& world) {
        if (targets.empty()) {
            return {};
        }
        for (const auto& track : world.animations) {
            occupied.insert(static_cast<usize>(track.objectIndex));
        }
        std::vector<std::string_view> names;
        for (const auto target : targets) {
            require(target < world.objects.size() && target < 65535 &&
                    occupied.insert(target).second, Failure::Rotator);
            const auto& object = world.objects[target];
            require((object.flags & WorldObject::kAnimated) != 0 &&
                    (object.flags & WorldObject::kParticles) == 0 && !object.name.empty(),
                    Failure::Rotator);
            names.push_back(object.name);
        }
        // A linked child would rotate along with the parent. Check each node
        // once, using the hierarchy already verified by topology().
        std::vector<bool> visited(world.objects.size());
        for (usize i = 0; i < targets.size(); ++i) {
            const auto id = targets[i];
            if (visited[id]) {
                continue;
            }
            visited[id] = true;
            const auto& object = world.objects[id];
            require(object.noCollision || (object.collisionTriangleCount == 0), Failure::Rotator);
            for (auto child = object.childIndex; child >= 0;
                 child = world.objects[static_cast<usize>(child)].nextIndex) {
                targets.push_back(static_cast<usize>(child));
            }
        }
        return names;
    }
};

// Matching is by the referenced definition and the fields carrying native
// semantics. An ordinal can change when an editor removes an unrelated item.
using Marker = std::pair<Definition, std::array<u8, ItemInstanceRecord::kSize>>;

Marker marker(Definition def, Bytes item) {
    auto row = copyOf<ItemInstanceRecord::kSize>(item, 0);
    row[0] = row[1] = 0;
    if (readU32LE(def, 0) == 9 && readU32LE(def, 4) == 0) {
        def = portalTemplate(def);
        row[2] = 0; // party size has already been checked
        row[3] &= static_cast<u8>(~ItemInstance::kNoGeometry);
        std::fill_n(row.begin() + 24, 24, u8{});
    }
    return {def, row};
}

bool requirement(u32 subtype, const Params& p) {
    // LevelTriggers::flagsOf overrides the low byte for the fixed bridge kinds.
    return (subtype < 20 || subtype == 24 || subtype > 29) && ((p[2] & 0x40) != 0);
}

bool towerScript(const Params& p) {
    const auto named = [](u8 id) { return id == 104 || id == 199 || id == 240 || id == 255; };
    return named(p[6]) || named(p[7]);
}

struct Controllers {
    std::multiset<Marker> required;
    std::multiset<Marker> ordinary;
    std::set<std::pair<Definition, Params>> inherited;
    std::set<std::pair<Definition, u32>> spinners;
    std::array<usize, 256> priorIds{};
    std::array<usize, 256> ids{};
    std::map<u32, usize> pads;
    bool tower;
    bool chain;
    bool remap;

    Controllers(usize role, u32 realm, usize index)
        : tower(role == 3 || role == 6), chain(index == 0 && (realm == 5 || realm == 6)),
          remap(role >= 6) {}

    void remember(Bytes source, Bytes file) {
        if (source.empty()) {
            return;
        }
        for (usize i = 0; i < readU32LE(source, 80); ++i) {
            const auto row = itemRow(source, i);
            const auto def = definition(source, readU16LE(row, 0));
            const auto type = readU32LE(def, 0);
            const auto subtype = readU32LE(def, 4);
            const auto p = copyOf<12>(row, 48);
            if (type == 5) {
                if (!requirement(subtype, p)) {
                    ++priorIds[p[6]];
                }
                inherited.emplace(nativeTemplate(def), p);
                if (tower && towerScript(p)) {
                    required.insert(marker(def, row));
                }
            } else if (type == 9) {
                (tower || chain || subtype != 0 ? required : ordinary).insert(marker(def, row));
            } else if (type == 12) {
                spinners.emplace(nativeTemplate(def), readU32LE(p, 0));
            } else {
                continue;
            }
            if (!remap) {
                const auto next = itemRow(file, i);
                const auto edited = definition(file, readU16LE(next, 0));
                require(type == 9 ? marker(def, row) == marker(edited, next)
                                  : nativeTemplate(def) == nativeTemplate(edited),
                        Failure::Controller);
            }
        }
    }

    void observe(const ItemInfoRecord& info, const ItemInstanceRecord& item) {
        if (info.type == ItemInfo::kTrigger && !requirement(info.subtype, item.params)) {
            ++ids[item.params[6]];
        } else if (info.type == ItemInfo::kTransporter) {
            ++pads[readU32LE(item.params, 0)];
        }
    }

    bool takeMarker(const Definition& def, Bytes row, bool special) {
        auto& source = special ? required : ordinary;
        const auto it = source.find(marker(def, row));
        if (it == source.end()) {
            return false;
        }
        source.erase(it);
        return true;
    }

    void trigger(const WorldFile& world, const Definition& def, Bytes row, const Params& p,
                 std::set<usize>& targets) {
        const auto subtype = readU32LE(def, 4);
        const bool original = inherited.contains({nativeTemplate(def), p});
        if (tower && towerScript(p)) {
            require(takeMarker(def, row, true), Failure::Controller);
        }
        const bool lock = requirement(subtype, p);
        const usize self = !lock && p[6] == p[7] ? 1 : 0;
        if ((p[7] != 0u) && ids[p[7]] <= self) {
            // Some shipped levels already name an absent or requirement-only
            // peer. Never extend that exception to a newly broken chain.
            require(original && priorIds[p[7]] <= self, Failure::Controller);
        }
        if (lock && !original) {
            require(p[6] <= 8 || (p[6] >= 101 && p[6] <= 103), Failure::Controller);
        }
        const auto objectId = static_cast<s16>(readU16LE(p, 0));
        if (objectId == -1 || objectId == -2) {
            // Original link-only and camera pads use these negative sentinels.
            require(original || p[7] != 0, Failure::SwitchTarget);
            return;
        }
        const auto target = static_cast<usize>(objectId);
        require(target < world.objects.size(), Failure::SwitchTarget);
        targets.insert(target);
        require(targets.size() <= 2048 && targets.size() * world.objects.size() <= 16'777'216,
                Failure::SwitchTarget);
        const auto& object = world.objects[target];
        const auto closed = static_cast<s16>(readU16LE(p, 8));
        const auto open = static_cast<s16>(readU16LE(p, 10));
        if (!original && closed != open) {
            require(((object.flags & WorldObject::kAnimated) != 0u) &&
                    (object.noCollision || object.collisionTriangleCount > 0), Failure::MoverFlag);
        }
        require(scalar(object.position.y + 0.1f * static_cast<f32>(closed)) &&
                scalar(object.position.y + 0.1f * static_cast<f32>(open)), Failure::SwitchMotion);
    }
};

void choices(const WorldFile& world, usize ref, std::vector<usize>& heights, usize depth = 0) {
    // Chests::resolveContents gives us eight visits including the final item.
    require(ref < world.itemInfos.size() && depth < 8, Failure::Definition);
    const auto& info = world.itemInfos[ref];
    if (heights[ref] != 0u) {
        require(depth + heights[ref] <= 8, Failure::Definition);
        return;
    }
    usize height = 1;
    if (info.type == ItemInfoRecord::kChoiceList) {
        require(!info.choices.empty() && info.choices.size() == static_cast<usize>(info.subtype),
                Failure::Definition);
        for (const auto entry : info.choices) {
            const auto child = static_cast<usize>(entry);
            choices(world, child, heights, depth + 1);
            height = std::max(height, 1 + heights[child]);
        }
    }
    heights[ref] = height;
}

bool parameters(const WorldFile& world, const ItemInfoRecord& info, const Params& p,
                const std::set<Params>& presets, const Controllers& controllers) {
    const auto real = [&](usize at) { return std::bit_cast<f32>(readU32LE(p, at)); };
    const auto tail = [&](usize begin) {
        return std::ranges::any_of(presets, [&](const auto& sample) {
            return sameRange(sample, p, begin, 12 - begin);
        });
    };
    switch (info.type) {
    case ItemInfo::kContainer:
        return (readU32LE(p, 0) == 0xffffffffU ||
                readU32LE(p, 0) < world.itemInfos.size()) && tail(6);
    case ItemInfo::kTransporter: {
        const auto id = readU32LE(p, 0);
        const auto to = readU32LE(p, 4);
        const auto found = controllers.pads.find(to);
        return found != controllers.pads.end() && found->second > static_cast<usize>(id == to) && tail(8);
    }
    case ItemInfo::kPlacedEnemy:
        return scalar(real(4)) && tail(10);
    case 13: // native ambient sound or music area
        return scalar(real(0)) && real(0) >= 0;
    default:
        break;
    }
    if (presets.contains(p)) {
        return true;
    }
    switch (info.type) {
    case ItemInfo::kPowerup:
        return (info.subtype == ItemInfo::kKey || info.subtype == ItemInfo::kScroll) && tail(2);
    case ItemInfo::kGenerator:
        return readU16LE(p, 0) <= 3 && readU16LE(p, 4) <= 32767 &&
               readU16LE(p, 6) <= 32767 && tail(8);
    case ItemInfo::kTrap:
    case ItemInfo::kObstacle:
        return tail(4);
    default:
        return false;
    }
}

std::vector<std::string_view> actors(const Library& library, const WorldFile& world, Bytes file,
                                    Bytes original, Controllers& controllers) {
    const auto& items = world.itemInstances;
    require(items.size() <= 32768 && world.itemInfos.size() <= 32768, Failure::Definition);
    controllers.remember(original, file);
    std::vector<usize> heights(world.itemInfos.size());
    for (usize i = 0; i < world.itemInfos.size(); ++i) {
        const auto& info = world.itemInfos[i];
        choices(world, i, heights);
        const auto def = definition(file, i);
        if (info.type == 9 && info.subtype == 0 && info.name == "EXIT_PORTAL") {
            require(info.radius > 0 && info.radius < 256 && info.height > 0 && info.height < 256 &&
                    library.portalTemplates.contains(portalTemplate(def)), Failure::Definition);
        } else {
            require(def == kSpin || library.presets.contains(nativeTemplate(def)), Failure::Definition);
        }
    }
    for (const auto& item : items) {
        const auto ref = static_cast<usize>(item.info);
        require(ref < world.itemInfos.size() && vector(item.position) && vector(item.rotation) &&
                partySize(item.minPlayers), Failure::GameplayItem);
        controllers.observe(world.itemInfos[ref], item);
    }
    RotatingArt spins;
    std::set<usize> switchTargets;
    for (usize i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        const auto ref = static_cast<usize>(item.info);
        const auto& info = world.itemInfos[ref];
        const auto& p = item.params;
        const auto def = definition(file, ref);
        const auto row = itemRow(file, i);
        if (info.type == ItemInfo::kTrigger) {
            spins.occupied.insert(readU16LE(p, 0));
            controllers.trigger(world, def, row, p, switchTargets);
        } else if (info.type == ItemInfo::kRotator) {
            require(++spins.count <= Rotators::kMaxCursors, Failure::Rotator);
            const auto target = readU32LE(p, 0);
            const auto it = controllers.spinners.find({nativeTemplate(def), target});
            if (nativeTemplate(def) == nativeTemplate(kSpin) && it == controllers.spinners.end()) {
                spins.add(row, def);
            } else {
                require(scalar(std::bit_cast<f32>(readU32LE(p, 4))) &&
                        scalar(std::bit_cast<f32>(readU32LE(p, 8))), Failure::Rotator);
                if (it != controllers.spinners.end()) {
                    require(target < world.objects.size() || target == 0xffffffffU, Failure::Rotator);
                    controllers.spinners.erase(it);
                    spins.occupied.insert(target);
                } else {
                    // New destinations must meet the decorative mesh, hierarchy
                    // and controller checks, even for a genuine native definition.
                    spins.targets.push_back(target);
                }
            }
        } else if (info.type == 9) {
            const bool special = controllers.tower || controllers.chain || info.subtype != 0;
            if (!controllers.takeMarker(def, row, special)) {
                require(info.subtype == 0 && info.name == "EXIT_PORTAL" &&
                        item.minPlayers == 1 && item.flags == 0 && item.triangleIndex == -1 &&
                        std::ranges::all_of(row.subspan(6, 18), [](u8 n) { return n == 0; }) &&
                        std::ranges::all_of(p, [](u8 n) { return n == 0; }), Failure::Controller);
            }
        } else {
            // Several stock stages place a choice list directly on the floor.
            require(parameters(world, info, p, library.presets.at(nativeTemplate(def)), controllers),
                    Failure::GameplayItem);
        }
    }
    require(controllers.required.empty(), Failure::Controller);
    return spins.check(world);
}
}

int validateLFNative(std::span<char*> handles, usize role, usize index, LFReadHandle read) {
    // The launcher's fixed handle header is followed by WAD donors, a zero
    // delimiter, then independently authenticated original world files.
    auto phase = Failure::Descriptor;
    try {
        require(role >= 3 && role <= 7 && handles.size() >= 15, Failure::Descriptor);
        const bool added = role == 5;
        const auto wad = read(handles[4]);
        usize donorStart = 13;
        bool matched = !added && descriptor(wad, read(handles[5]), index, false);
        while (donorStart < handles.size() && std::string_view(handles[donorStart]) != "0") {
            if (added && !matched) {
                matched = descriptor(wad, read(handles[donorStart]), index, true);
            }
            ++donorStart;
        }
        require(matched && ++donorStart < handles.size(), Failure::Descriptor);
        Budget budget;
        phase = Failure::Topology;
        const auto bytes = read(handles[0]);
        const auto world = WorldFile::parse(bytes);
        topology(budget, world);
        phase = Failure::Definition;
        Library library;
        for (usize i = donorStart; i < handles.size(); ++i) {
            donor(library, read(handles[i]));
        }
        const auto original = added ? std::vector<u8>{} : read(handles[1]);
        Controllers controllers(role, readU32LE(wad, wad.size() - kDirectory - kHeader), index);
        const auto decorations = actors(library, world, bytes, original, controllers);
        phase = Failure::Art;
        models(budget, read(handles[2]), read(handles[3]), Failure::Art, decorations);
        if (std::string_view(handles[6]) != "0") {
            phase = Failure::Motion;
            animation(budget, read(handles[6]));
        }
        phase = Failure::Bank;
        for (const usize i : {7U, 10U}) {
            if (std::string_view(handles[i]) != "0") {
                models(budget, read(handles[i]), read(handles[i + 1]), Failure::Bank);
                animation(budget, read(handles[i + 2]));
            }
        }
        return 0;
    } catch (const FormatError&) {
        // Report the parser that rejected the input without echoing file contents.
        return static_cast<int>(phase);
    } catch (Failure reason) {
        return static_cast<int>(reason);
    }
}
}
