// Native campaign validation runs in a separate, capability-free process. The parent
// supplies read-only file handles, never package-controlled paths or plugin code.
#include <memory>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <set>
#include <source_location>
#include <span>
#include <string_view>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"

#include "formats/GcTexture.h"
#include "formats/GeometryStream.h"
#include "formats/WorldDataWad.h"
#include "formats/WorldFile.h"
#include "game/level/LFAdmission.h"
#include "game/level/LFDecodeInput.h"
#include "game/level/LFNativeDecode.h"

namespace {
using namespace gdl;
using namespace gdl::formats;
using Bytes = std::span<const u8>;

using game::LFDecoderFailure;

struct InvalidInput {
    int code;
};

void check(bool ok, LFDecoderFailure failure = LFDecoderFailure::Other,
           std::source_location location = std::source_location::current()) {
    if (!ok) {
        throw InvalidInput{failure == LFDecoderFailure::Other
                               ? 1000 + static_cast<int>(location.line())
                               : static_cast<int>(failure)};
    }
}

uintptr_t number(std::string_view text) {
    uintptr_t value = 0;
    const auto* const end = std::to_address(text.end());
    const auto result = std::from_chars(std::to_address(text.begin()), end, value);
    check(result.ec == std::errc{} && result.ptr == end);
    return value;
}

std::vector<u8> input(std::string_view arg) {
    return game::readLFInput(number(arg));
}

bool point(Vec3 value) {
    return std::abs(value.x) < 32768 && std::abs(value.y) < 32768 &&
           std::abs(value.z) < 32768;
}

bool same(Bytes a, Bytes b, usize start, usize count) {
    return start <= a.size() && start <= b.size() && count <= a.size() - start &&
           count <= b.size() - start && std::ranges::equal(a.subspan(start, count),
                                                          b.subspan(start, count));
}

// Only positions in the stock object table may change. The Tower may also relocate
// the two original item tables to append its new ordinary exit records.
void stockWorld(Bytes bytes, Bytes base, bool tower) {
    check(bytes.size() >= base.size() && same(bytes, base, 0, 72));
    const usize offset = readU32LE(base, 4);
    const usize end = offset + 60ULL * readU32LE(base, 0);
    check(end <= base.size() && same(bytes, base, 88, offset - 88));
    for (usize at = offset; at < end; at += 60) {
        check(same(bytes, base, at, 28) && same(bytes, base, at + 40, 20));
    }
    check(same(bytes, base, end, base.size() - end));
    if (!tower || bytes.size() == base.size()) {
        check(bytes.size() == base.size() && same(bytes, base, 72, 16));
        return;
    }
    usize cursor = base.size();
    for (const usize field : {72U, 80U}) {
        const usize stride = field == 72 ? 80 : 60;
        const usize count = readU32LE(bytes, field);
        const usize old = readU32LE(base, field);
        check(cursor == readU32LE(bytes, field + 4) && old <= count &&
              count <= (bytes.size() - cursor) / stride);
        check(std::ranges::equal(base.subspan(readU32LE(base, field + 4), old * stride),
                                 bytes.subspan(cursor, old * stride)));
        cursor += count * stride;
    }
    check(cursor == bytes.size());
}

void addedDescriptor(Bytes wad, Bytes town, usize index) {
    // The approved editor uses the original Town camera, enemies, sound and maps,
    // and generates its own level table. No arbitrary asset names or movie paths.
    constexpr usize kLevels = 1636;
    constexpr usize kDirectory = 128;
    constexpr usize kWorld = 56;
    constexpr usize kSize = WorldDataFile::kLevelSize;
    check(wad.size() >= kLevels + kWorld + kDirectory + kSize &&
          (wad.size() - kLevels - kWorld - kDirectory) % kSize == 0);
    const usize table = wad.size() - kDirectory;
    const usize count = (table - kWorld - kLevels) / kSize;
    check(index < count && table == readU32LE(wad, 0) && same(wad, town, 4, kLevels - 4));
    const auto dirs = wad.subspan(table);
    const auto original = town.subspan(readU32LE(town, 0));
    check(same(dirs, original, 0, 104) && readU32LE(dirs, 104) == count &&
          same(dirs, original, 108, 8) && readU32LE(dirs, 116) == table - kWorld &&
          same(dirs, original, 120, 8));
    const auto header = wad.subspan(table - kWorld, kWorld);
    const auto oldHeader = town.subspan(readU32LE(original, 116), kWorld);
    check(readU32LE(header, 0) == 14 && same(header, oldHeader, 4, 20) &&
          readU16LE(header, 24) == count && same(header, oldHeader, 26, 30));
    const auto descriptor = WorldDataFile::parse(wad);
    check(descriptor.levels.size() == count);
    for (usize row = 0; row < count; ++row) {
        const auto record = wad.subspan(kLevels + kSize * row, kSize);
        const auto first = town.subspan(kLevels, kSize);
        const auto& level = descriptor.levels[row];
        check(same(record, first, 0, 8) && same(record, first, 36, 16) &&
              same(record, first, 68, 24) && same(record, first, 94, 18) &&
              same(record, first, 148, 88) && level.rune == 0 && level.legend == 0 &&
              level.bossType == -1 && level.movie.empty() && level.mapIndex == -1 &&
              !level.name.empty() && std::ranges::all_of(level.name, [](char ch) {
                  return (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
              }));
        check(game::validLFEnvironment(record), LFDecoderFailure::Descriptor);
    }
}

void addedArt(const WorldFile& world, Bytes art, Bytes pixels) {
    check(!world.objects.empty() && !world.collision.empty() && world.animations.empty() &&
          world.particles.empty() && point(world.minBounds) && point(world.maxBounds));
    check(world.objects.size() + world.collision.size() + world.locators.size() +
              world.itemInstances.size() <= 1'048'576);
    const auto archive = ModelArchive::parse(art);
    const auto& images = archive.bitmaps();
    u64 decoded = 0;
    for (const auto& bitmap : images) {
        if ((bitmap.width == 0u) && (bitmap.height == 0u)) {
            continue;
        }
        check((bitmap.width != 0u) && (bitmap.height != 0u) && bitmap.width <= 4096 && bitmap.height <= 4096 &&
              bitmap.frameCount == 0 && (bitmap.flags & bitmap_flags::kExternal) == 0);
        const usize size = bitmapDataSize(bitmap);
        check(size > 0 && bitmap.dataOffset <= pixels.size() &&
              size <= pixels.size() - bitmap.dataOffset);
        decoded += u64{4} * bitmap.width * bitmap.height;
        check(decoded <= 512ULL * 1024 * 1024);
        const auto image = decodeGcTexture(bitmap, pixels);
        check(image.width == bitmap.width && image.height == bitmap.height);
    }
    for (const auto& def : archive.objectDefs()) {
        check(def.objectIndex >= 0 && static_cast<usize>(def.objectIndex) < archive.objects().size());
    }
    u64 geometry = 0;
    for (const auto& object : archive.objects()) {
        check(std::isfinite(object.boundingRadius) && object.boundingRadius >= 0 &&
              object.boundingRadius < 32768);
        Mesh mesh;
        for (const auto& part : object.subObjects) {
            check(part.textureIndex < images.size() && part.lightmapIndex < images.size() &&
                  images[part.textureIndex].width != 0 &&
                  ((part.lightmapIndex == 0u) || images[part.lightmapIndex].width != 0));
            decodeGeometryStream(part.geometry, part.textureIndex, part.lightmapIndex, mesh);
        }
        geometry += mesh.vertices.size() * sizeof(MeshVertex) + mesh.triangleCount() * 12;
        check(geometry <= 512ULL * 1024 * 1024);
        for (const auto& part : mesh.parts) {
            for (const u32 i : part.indices) {
                check(i < mesh.vertices.size());
            }
        }
    }
    for (const auto& locator : world.locators) {
        check(point(locator.position) && point(locator.rotation));
    }
    for (const auto& face : world.collision) {
        check(point(face.normal) && std::ranges::all_of(face.vertices, point));
    }
    for (usize i = 0; i < world.objects.size(); ++i) {
        const auto& object = world.objects[i];
        const auto link = [&](s16 at) {
            return at == -1 || (at > 0 && static_cast<usize>(at) > i &&
                                static_cast<usize>(at) < world.objects.size());
        };
        check(link(object.nextIndex) && link(object.childIndex) &&
              object.childIndex == -1 && archive.findObject(object.name).has_value() &&
              object.radius >= 0 && object.radius < 32768 && object.collisionTriangleCount >= 0);
        if (object.collisionTriangleCount != 0) {
            check(object.collisionTriangleIndex >= 0 &&
                  static_cast<usize>(object.collisionTriangleIndex) +
                      static_cast<usize>(object.collisionTriangleCount) <= world.collision.size());
        }
    }
}

// A copy of a named item is eligible only if the definition and all non-pose data
// match the independently verified Fields world. The file never selects a stock offset.
Bytes record(Bytes bytes, usize table, usize index, usize stride) {
    const usize offset = readU32LE(bytes, table + 4);
    check(index < readU32LE(bytes, table) && offset <= bytes.size() &&
          index < (bytes.size() - offset) / stride);
    return bytes.subspan(offset + index * stride, stride);
}

struct ItemBudget {
    usize pickups = 0;
    usize enemies = 0;
    std::set<usize> targets;
};

void gameplayItem(const WorldFile& world, Bytes bytes, Bytes fields, usize index,
                  ItemBudget& budget) {
    const auto& item = world.itemInstances[index];
    const auto ref = static_cast<usize>(item.info);
    const auto& info = world.itemInfos[ref];
    const auto row = record(bytes, 80, index, ItemInstanceRecord::kSize);
    const auto definition = record(bytes, 72, ref, ItemInfoRecord::kSize);
    auto original = [&](usize kind) {
        return std::ranges::equal(definition, record(fields, 72, kind, ItemInfoRecord::kSize));
    };
    if (info.type == 5) {
        const bool elevator = original(32);
        check((elevator || original(137)) && item.flags == 0 &&
              (item.triangleIndex == -1 || (!elevator && item.triangleIndex == 0)) &&
              std::ranges::all_of(row.subspan(6, 18), [](u8 value) { return value == 0; }),
              LFDecoderFailure::SwitchRecord);
        const auto& p = item.params;
        const auto target = static_cast<s16>(readU16LE(p, 0));
        const auto closed = static_cast<s16>(readU16LE(p, 8));
        const auto open = static_cast<s16>(readU16LE(p, 10));
        const auto node = static_cast<usize>(target);
        check(target > 0 && node < world.objects.size() && !world.objects[node].noCollision &&
              world.objects[node].collisionTriangleCount > 0 && budget.targets.size() < 32 &&
              budget.targets.insert(node).second, LFDecoderFailure::SwitchTarget);
        check(readU16LE(p, 2) == (elevator ? 0 : 2) && p[4] >= 1 && p[4] <= 32 &&
              p[5] == 255 && p[6] == 0 && p[7] == 0 && ((closed == 0) != (open == 0)) &&
              std::abs(closed) <= 1000 && std::abs(open) <= 1000,
              LFDecoderFailure::SwitchMotion);
        return;
    }
    usize source = 0;
    if (info.type == 1 && info.subtype == 3 && original(44)) {
        source = 239; // BANANNA
    } else if (info.type == 1 && info.subtype == 4 && original(98)) {
        source = 367; // POT_YEL
    } else {
        check(info.type == 4 && original(35), LFDecoderFailure::GameplayItem);
        source = 57; // GRU
    }
    if (info.type == 1) {
        check(++budget.pickups <= 1024);
    } else {
        check(++budget.enemies <= 128);
    }
    const auto reference = record(fields, 80, source, ItemInstanceRecord::kSize);
    check(same(row, reference, 2, 22) && same(row, reference, 48, 12),
          LFDecoderFailure::GameplayItem);
}

int validate(std::span<char*> argv) {
    const auto role = number(argv[1]);
    const auto index = number(argv[2]);
    const auto bytes = input(argv[3]);
    const auto base = input(argv[4]);
    if (role < 2) {
        stockWorld(bytes, base, role == 0);
    } else {
        addedDescriptor(input(argv[7]), base, index);
    }
    const auto world = WorldFile::parse(bytes);
    for (const auto& object : world.objects) {
        check(point(object.position));
    }
    if (role == 2) {
        addedArt(world, input(argv[5]), input(argv[6]));
    }
    const auto fields = role == 2 ? input(argv[8]) : std::vector<u8>{};
    ItemBudget budget;
    const usize start = role == 2 ? 0 : readU32LE(base, 80);
    for (usize i = start; i < world.itemInstances.size(); ++i) {
        const auto& item = world.itemInstances[i];
        check(item.info >= 0 && static_cast<usize>(item.info) < world.itemInfos.size());
        const auto& info = world.itemInfos[static_cast<usize>(item.info)];
        check(point(item.position) && point(item.rotation) && item.minPlayers == 1);
        if (role == 2 && info.type != 9) {
            gameplayItem(world, bytes, fields, i, budget);
        } else {
            check(info.type == 9 && info.subtype == 0 && info.radius > 0 && info.radius < 256 &&
                  info.height > 0 && info.height < 256 && info.name == "EXIT_PORTAL" &&
                  std::ranges::all_of(item.params, [](u8 ch) { return ch == 0; }));
        }
    }
    if (role == 2) {
        // Native moving surfaces use object-local triangles. A stationary batch
        // cannot follow a switch, and unbound movers have no approved controller.
        for (usize i = 0; i < world.objects.size(); ++i) {
            const bool moving = (world.objects[i].flags & WorldObject::kAnimated) != 0;
            check(moving == budget.targets.contains(i), LFDecoderFailure::MoverFlag);
        }
    }
    return 0;
}
}

int main(int argc, char** argv) {
    if (argc < 9 || argc > 256 || !gdl::game::isolateLFDecoder(argc, argv)) {
        return 2;
    }
    try {
        const std::span args{argv, static_cast<gdl::usize>(argc)};
        const auto role = number(args[1]);
        if (role >= 3) {
            return gdl::game::validateLFNative(args.subspan(3), role, number(args[2]), input);
        }
        return argc == 9 ? validate(args) : 2;
    } catch (InvalidInput reason) {
#ifdef _WIN32
        return reason.code;
#else
        // POSIX process exit statuses carry only eight bits.
        return reason.code > 255 ? static_cast<int>(LFDecoderFailure::Other) : reason.code;
#endif
    } catch (const std::exception&) {
        return 3;
    }
}
