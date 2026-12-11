#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/ItemArchive.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/world/TextureAnimator.h"
#include "engine/world/TreeModel.h"
#include "engine/world/TreePose.h"
#include "engine/world/WorldCamera.h"

#include "expansions/n64/formats/LegendsN64Movie.h"

namespace gdl::game {

/**
 * A movie of game.bin's movie player (e0073320..e0074730) drawn live: the tree each of its anims
 * plays, posed at the movie's frame, the trees a PROP hangs under another's node there, the
 * archive's free-running texture cycles, and the movie's camera.
 *
 * It is drawn unlit, every model at its textures' own colours. The N64 lights a movie's models
 * with its LITE records' point lights (per model, e0019314; vertex by vertex for a PROP's
 * kVertexLit model, e001a51c) and an ambient the records set; how bright that comes out on
 * screen was not established, so no part of it is copied.
 */
class LegendsN64MovieScene {
public:
    /** Movie frames a second: e0074614(0, 1) adds one a game frame, and the N64 runs its title
     * screen at 30 (assumed; the flipbooks' rate 16 is 30 a second too). */
    static constexpr s64 kFrameRate = 30;
    static constexpr std::string_view kModels = "objects.wad";
    static constexpr std::string_view kSequences = "seq.wad";

    LegendsN64MovieScene() = default;
    LegendsN64MovieScene(const LegendsN64MovieScene&) = delete;
    LegendsN64MovieScene& operator=(const LegendsN64MovieScene&) = delete;
    LegendsN64MovieScene(LegendsN64MovieScene&&) = delete;
    LegendsN64MovieScene& operator=(LegendsN64MovieScene&&) = delete;
    ~LegendsN64MovieScene() = default;

    /**
     * Loads the movie `movie` of the movie folder `directory`, whose objects.wad and seq.wad
     * hold its models and trees, reading them with game.bin's bytes `program`; the archive's
     * own complaints go to `warnings`. False when the folder lacks objects.wad. A movie that
     * names a tree the archive lacks, plays an anim at another rate than kFrameRate, has no
     * camera, or whose trees do not bind, throws FormatError.
     */
    bool load(RenderDevice& device, const std::filesystem::path& directory,
              const formats::LegendsN64Movie& movie, std::span<const u8> program,
              std::vector<std::string>& warnings);

    /** The movie frame `time` ticks of `tickRate` a second come to (60 a second when the rate
     * is not positive). */
    static s64 frameAt(s32 time, s32 tickRate);

    /** The camera: its CAMS record's offset from the root, which its empty name leaves at
     * identity, turned half a turn about the vertical (e0073f08, e0013a70). */
    const WorldCamera& camera() const { return m_camera; }
    /** The view's width as an angle, in radians: the record's degrees (e0029164). */
    f32 horizontalFov() const { return m_horizontalFov; }
    /** The view's height to its width, 3 to 4. e0029164 makes the vertical angle from the
     * horizontal with a factor of 0.75 times the view's +0x18 over its width; that +0x18 equals
     * the width, giving a 4:3 view, is assumed, as the backdrop's even overfill of the frame
     * supports. */
    static constexpr f32 kAspect = 4.0f / 3.0f;
    /** The movie's world to the clip space of its 4:3 view, -1..1 across and up. */
    Mat4 viewProjection() const;

    /**
     * Draws the movie at movie frame `frame`, `toTarget` taking its view's clip space onto the
     * target's: the solid models first, depth-tested, then each translucent one (a texture with
     * alpha, or a model that writes no depth) from the farthest to the nearest.
     */
    void draw(RenderDevice& device, const Mat4& toTarget, s64 frame);

    /** How many trees the movie draws; for tests. */
    usize treeCount() const { return m_trees.size(); }
    /** The archive the trees are drawn from, null before a load; for tests. */
    const ItemArchive* archive() const { return m_archive.get(); }
    /** The model matrix tree `index` is drawn with at `frame`: the root's identity, or the
     * posed node a PROP hangs it under. For tests. */
    Mat4 placementOf(usize index, s64 frame);

private:
    /** A tree an anim plays. */
    struct Tree {
        const TreeInfo* info = nullptr;
        TreeModel model;
        TreePose pose;
        s64 start = 0;
        s64 end = 0;
        s32 frames = 1;
        bool loops = false;
        std::vector<bool> translucent; ///< per node: whether it waits for the solid models
        s32 host = -1;                 ///< the tree it hangs from, by a PROP's kAttach
        std::optional<usize> hostNode; ///< the node there; none hangs it from the root
    };

    /** Whether `tree` shows at `frame`: from its start, and to its end unless it loops or has
     * none. */
    static bool shown(const Tree& tree, s64 frame);
    /** Poses every tree at `frame`: a looping one wraps, another holds its last frame. */
    void pose(s64 frame);
    /** The model matrix tree `index` is drawn with, as posed. */
    Mat4 placement(usize index) const;

    std::unique_ptr<ItemArchive> m_archive;
    std::vector<std::unique_ptr<Tree>> m_trees;
    TextureAnimator m_textures;
    WorldCamera m_camera;
    f32 m_horizontalFov = 0.0f;
};

} // namespace gdl::game
