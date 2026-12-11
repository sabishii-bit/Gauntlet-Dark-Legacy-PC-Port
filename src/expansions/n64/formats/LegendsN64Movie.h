#pragma once

#include <span>
#include <string>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl::formats {

/** One sequence group a movie plays (ANIM, 24 bytes): its tree played from movie frame `start`,
 * to `end` or, at kLoops, on a loop for good. */
struct LegendsN64MovieAnim {
    static constexpr s16 kLoops = -2; ///< e0073b8c wraps the frame with fmod (e0011d40)
    std::string name;
    s16 rate = 30; ///< frames a second; the record's 0 means 30 (e0073628)
    u16 flags = 0;
    s16 start = 0;
    s16 end = 0;
};

/** A node of one of the movie's trees, found by name, and what is done to it while the movie
 * is between `start` and `end` (PROP, 48 bytes). */
struct LegendsN64MovieProp {
    /** Hangs the tree of anim `attached` under the node (e0073d98 through e0027188). */
    static constexpr u16 kAttach = 0x8;
    /** Lights the node's model on the CPU, vertex by vertex (e001a458). */
    static constexpr u16 kVertexLit = 0x10;
    std::string name;
    s16 anim = -1;     ///< whose tree the name is looked for in; negative ends the list
    s16 attached = -1; ///< the anim kAttach hangs there
    u16 flags = 0;
    s16 start = 0;
    s16 end = -1; ///< negative: to the movie's end
};

/** The movie's camera (CAMS, 68 bytes): a node of an anim's tree, the root without a name,
 * moved by `offset` and turned half a turn about the vertical (e0073f08). */
struct LegendsN64MovieCamera {
    std::string name;
    s16 anim = -1;
    s16 fieldOfView = 0; ///< degrees across the picture (e0029164)
    s16 start = 0;
    s16 end = -1;
    Vec3 offset{0.0f}; ///< in the port's world: the stored x negated, as BODY positions are
};

/** A light of the movie (LITE, 80 bytes). One whose anim is negative sets the scene's ambient
 * scale instead (e001be20). The others are point lights hung `offset` from their node,
 * reaching `range`, coloured `colour` x `intensity`, which e0074274 varies each frame by
 * 1 - amplitude * sin(pi * ((frame + phase) mod period) / period). */
struct LegendsN64MovieLight {
    std::string name;
    s16 anim = -1;
    s16 start = 0;
    s16 end = -1;
    Vec3 offset{0.0f}; ///< in the port's world: the stored x negated
    f32 range = 0.0f;
    f32 intensity = 0.0f; ///< the ambient scale, for an ambient record
    Color colour = Color::white();
    s16 period = 0;
    s16 phase = 0;
    f32 amplitude = 0.0f;

    bool ambient() const { return anim < 0; }
};

/** A movie of game.bin's movie player (e0073320..e0074730): the records its wad holds. */
struct LegendsN64Movie {
    std::vector<LegendsN64MovieAnim> anims;
    std::vector<LegendsN64MovieProp> props;
    std::vector<LegendsN64MovieCamera> cameras;
    std::vector<LegendsN64MovieLight> lights;
};

/** Reads a movie wad (movie.wad, justloop.wad): its ANIM, PROP, CAMS and LITE sections, as
 * e0073348 indexes them. A wad without one of them has none of those records; a section that
 * does not fit the file, or a record naming an anim the movie does not have, throws
 * FormatError. */
LegendsN64Movie decodeLegendsN64Movie(std::span<const u8> bytes);

} // namespace gdl::formats
