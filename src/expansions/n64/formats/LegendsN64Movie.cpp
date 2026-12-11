#include "expansions/n64/formats/LegendsN64Movie.h"

#include <bit>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

#include "engine/core/Error.h"
#include "engine/io/ByteReader.h"

namespace gdl::formats {
namespace {

void require(bool condition, std::string_view message) {
    if (!condition) {
        throw FormatError("N64 Legends movie: " + std::string(message));
    }
}

void range(std::span<const u8> bytes, usize at, usize size) {
    require(at <= bytes.size() && size <= bytes.size() - at, "truncated movie data");
}

/** A section of the wad: where its records start and how many there are. */
struct Section {
    usize offset = 0;
    usize count = 0;
};

constexpr usize kMaxSections = 64;
constexpr usize kMaxRecords = 1024;

/** The section `tag` of the directory e001c408 reads (twelve bytes an entry: the tag, the
 * records' offset, their count), its records `size` bytes each; none when the wad lacks it. */
std::optional<Section> section(std::span<const u8> bytes, std::string_view tag, usize size) {
    range(bytes, 0, 8);
    const usize directory = readU32BE(bytes, 0);
    const usize entries = readU32BE(bytes, 4);
    require(entries <= kMaxSections, "too many sections");
    range(bytes, directory, entries * 12);
    for (usize i = 0; i < entries; ++i) {
        const usize at = directory + i * 12;
        if (std::string_view{std::bit_cast<const char*>(bytes.data() + at), 4} != tag) {
            continue;
        }
        const Section found{readU32BE(bytes, at + 4), readU32BE(bytes, at + 8)};
        require(found.count <= kMaxRecords, "too many records");
        range(bytes, found.offset, found.count * size);
        return found;
    }
    return std::nullopt;
}

std::string name(std::span<const u8> bytes, usize at, usize size) {
    usize length = 0;
    while (length < size && bytes[at + length] != 0) {
        ++length;
    }
    return {std::bit_cast<const char*>(bytes.data() + at), length};
}

s16 signed16(std::span<const u8> bytes, usize at) {
    return static_cast<s16>(readU16BE(bytes, at));
}

f32 real(std::span<const u8> bytes, usize at) {
    const f32 value = std::bit_cast<f32>(readU32BE(bytes, at));
    require(std::isfinite(value), "non-finite value");
    return value;
}

/** A position as stored, x negated into the port's world. */
Vec3 position(std::span<const u8> bytes, usize at) {
    return {-real(bytes, at), real(bytes, at + 4), real(bytes, at + 8)};
}

void requireAnim(s16 anim, usize anims) {
    require(anim < 0 || static_cast<usize>(anim) < anims, "record names an anim the movie lacks");
}

} // namespace

LegendsN64Movie decodeLegendsN64Movie(std::span<const u8> bytes) {
    LegendsN64Movie movie;
    if (const auto anims = section(bytes, "ANIM", 24)) {
        for (usize i = 0; i < anims->count; ++i) {
            const usize at = anims->offset + i * 24;
            LegendsN64MovieAnim anim;
            anim.name = name(bytes, at, 16);
            anim.rate = signed16(bytes, at + 0x10);
            if (anim.rate == 0) {
                anim.rate = 30;
            }
            require(anim.rate > 0, "nonpositive anim rate");
            anim.flags = readU16BE(bytes, at + 0x12);
            anim.start = signed16(bytes, at + 0x14);
            anim.end = signed16(bytes, at + 0x16);
            movie.anims.push_back(std::move(anim));
        }
    }
    const usize animCount = movie.anims.size();
    if (const auto props = section(bytes, "PROP", 48)) {
        for (usize i = 0; i < props->count; ++i) {
            const usize at = props->offset + i * 48;
            LegendsN64MovieProp prop;
            prop.anim = signed16(bytes, at + 0x20);
            if (prop.anim < 0) {
                break; // e0073670 and e0073d98 stop at the first such record.
            }
            prop.name = name(bytes, at, 32);
            prop.attached = signed16(bytes, at + 0x22);
            prop.flags = readU16BE(bytes, at + 0x24);
            prop.start = signed16(bytes, at + 0x28);
            prop.end = signed16(bytes, at + 0x2a);
            requireAnim(prop.anim, animCount);
            requireAnim(prop.attached, animCount);
            movie.props.push_back(std::move(prop));
        }
    }
    if (const auto cameras = section(bytes, "CAMS", 68)) {
        for (usize i = 0; i < cameras->count; ++i) {
            const usize at = cameras->offset + i * 68;
            LegendsN64MovieCamera camera;
            camera.anim = signed16(bytes, at + 0x20);
            if (camera.anim < 0) {
                break; // e0073750 stops at the first such record.
            }
            camera.name = name(bytes, at, 32);
            camera.fieldOfView = signed16(bytes, at + 0x22);
            require(camera.fieldOfView > 0 && camera.fieldOfView < 180, "invalid field of view");
            camera.start = signed16(bytes, at + 0x24);
            camera.end = signed16(bytes, at + 0x26);
            camera.offset = position(bytes, at + 0x28);
            requireAnim(camera.anim, animCount);
            movie.cameras.push_back(std::move(camera));
        }
    }
    if (const auto lights = section(bytes, "LITE", 80)) {
        for (usize i = 0; i < lights->count; ++i) {
            const usize at = lights->offset + i * 80;
            LegendsN64MovieLight light;
            light.name = name(bytes, at, 32);
            light.anim = signed16(bytes, at + 0x20);
            light.start = signed16(bytes, at + 0x24);
            light.end = signed16(bytes, at + 0x26);
            light.offset = position(bytes, at + 0x28);
            light.range = real(bytes, at + 0x34);
            light.intensity = real(bytes, at + 0x38);
            light.colour = Color::rgba(bytes[at + 0x3c], bytes[at + 0x3d], bytes[at + 0x3e]);
            light.period = signed16(bytes, at + 0x44);
            light.phase = signed16(bytes, at + 0x46);
            light.amplitude = real(bytes, at + 0x48);
            requireAnim(light.anim, animCount);
            movie.lights.push_back(std::move(light));
        }
    }
    return movie;
}

} // namespace gdl::formats
