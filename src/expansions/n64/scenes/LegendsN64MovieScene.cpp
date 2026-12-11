#include "expansions/n64/scenes/LegendsN64MovieScene.h"

#include <algorithm>
#include <format>
#include <optional>
#include <utility>

#include "engine/core/Error.h"
#include "engine/core/Strings.h"
#include "engine/math/Math.h"

#include "expansions/n64/assets/LegendsN64Archive.h"
#include "expansions/n64/formats/LegendsN64Scene.h"

namespace gdl::game {
namespace {

void require(bool condition, std::string_view message) {
    if (!condition) {
        throw FormatError("N64 Legends movie: " + std::string(message));
    }
}

/**
 * The node a PROP names in `tree`, as e0027210 finds it: the first in the tree's order (the
 * node, its children, then its siblings) whose model's name, or for a group its own name,
 * equals `name` whatever the letter case; none when no node does.
 */
std::optional<usize> namedNode(const TreeInfo& tree, std::string_view name) {
    const std::string wanted = toLowerAscii(name);
    for (usize i = 0; i < tree.nodes.size(); ++i) {
        const TreeNodeInfo& node = tree.nodes[i];
        if (toLowerAscii(node.object.empty() ? node.name : node.object) == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

/** Whether node `node` of `tree` waits for the solid models: it writes no depth, or a part of
 * its model wears a texture with alpha. */
bool waitsForSolids(const TreeNodeInfo& node, ItemArchive& archive) {
    if (node.object.empty()) {
        return false;
    }
    if (!node.writesDepth()) {
        return true;
    }
    const auto model = archive.models.find(node.object);
    if (!model) {
        return false;
    }
    return std::ranges::any_of(archive.models.mesh(*model).parts, [&](const MeshPart& part) {
        return part.texture < archive.textures.size() &&
               archive.textures.entry(part.texture).translucent();
    });
}

} // namespace

bool LegendsN64MovieScene::load(RenderDevice& device, const std::filesystem::path& directory,
                                const formats::LegendsN64Movie& movie, std::span<const u8> program,
                                std::vector<std::string>& warnings) {
    auto archive = loadLegendsN64Archive(directory, warnings, program);
    if (!archive) {
        return false;
    }
    require(!movie.cameras.empty(), "no camera");
    const formats::LegendsN64MovieCamera& camera = movie.cameras.front();
    // Only a camera on the root is drawn: the title's has no name (e00b929c, identity).
    require(camera.name.empty(), "a camera on a named node");
    std::vector<std::unique_ptr<Tree>> trees;
    for (const formats::LegendsN64MovieAnim& anim : movie.anims) {
        require(anim.rate == kFrameRate,
                std::format("{} plays at {} frames a second", anim.name, anim.rate));
        // e001f594 plays the group's sequence whose name is zero.
        const auto found = archive->trees.find(formats::legendsN64TreeName(anim.name, ""));
        require(found.has_value(), std::format("no tree {}", anim.name));
        auto tree = std::make_unique<Tree>();
        tree->info = &archive->trees.tree(*found);
        require(!tree->info->sequences.empty(), std::format("{} has no sequence", anim.name));
        tree->frames = std::max(1, tree->info->sequences.front().frames);
        tree->start = anim.start;
        tree->end = anim.end;
        tree->loops = anim.end == formats::LegendsN64MovieAnim::kLoops;
        require(tree->model.bind(*tree->info, archive->models, archive->textures, device),
                std::format("{} does not bind", anim.name));
        tree->model.setAppearance({.unlit = true});
        tree->translucent.reserve(tree->info->nodes.size());
        for (const TreeNodeInfo& node : tree->info->nodes) {
            tree->translucent.push_back(waitsForSolids(node, *archive));
        }
        trees.push_back(std::move(tree));
    }
    for (const formats::LegendsN64MovieProp& prop : movie.props) {
        if ((prop.flags & formats::LegendsN64MovieProp::kAttach) == 0 || prop.attached < 0) {
            continue;
        }
        // e00736e0: a name not found hangs it from the tree's root. The title's hang from the
        // movie's start (e0073d98 attaches while the PROP runs, and nothing takes it back).
        Tree& attached = *trees[static_cast<usize>(prop.attached)];
        attached.host = prop.anim;
        attached.hostNode = namedNode(*trees[static_cast<usize>(prop.anim)]->info, prop.name);
    }
    for (const auto& tree : trees) {
        s32 host = tree->host;
        for (usize steps = 0; host >= 0; ++steps) {
            require(steps < trees.size(), "trees hang from each other");
            host = trees[static_cast<usize>(host)]->host;
        }
    }
    m_camera = WorldCamera{.position = camera.offset, .pitch = 0.0f, .yaw = kPi, .roll = 0.0f};
    m_horizontalFov = static_cast<f32>(camera.fieldOfView) * (kPi / 180.0f);
    m_textures.bind(archive->trees.textureAnimations(), archive->textures, device);
    m_trees = std::move(trees);
    m_archive = std::move(archive);
    return true;
}

s64 LegendsN64MovieScene::frameAt(s32 time, s32 tickRate) {
    const s64 rate = tickRate > 0 ? tickRate : 60;
    return static_cast<s64>(std::max(time, 0)) * kFrameRate / rate;
}

Mat4 LegendsN64MovieScene::viewProjection() const {
    return WorldCamera::projection(m_horizontalFov, kAspect) * m_camera.view();
}

bool LegendsN64MovieScene::shown(const Tree& tree, s64 frame) {
    return frame >= tree.start && (tree.loops || tree.end < 0 || frame <= tree.end);
}

void LegendsN64MovieScene::pose(s64 frame) {
    for (const auto& tree : m_trees) {
        // e0073b8c: a looping anim wraps its frame (fmod, e0011d40); another holds its last.
        const s64 since = std::max<s64>(frame - tree->start, 0);
        const s64 at = tree->loops ? since % tree->frames : std::min<s64>(since, tree->frames - 1);
        tree->pose.evaluate(*tree->info, 0, static_cast<f32>(at));
        tree->model.setFrame(0, static_cast<s32>(at));
    }
}

Mat4 LegendsN64MovieScene::placement(usize index) const {
    const Tree& tree = *m_trees[index];
    if (tree.host < 0) {
        return Mat4{1.0f};
    }
    const auto host = static_cast<usize>(tree.host);
    const Mat4 root = placement(host);
    const auto matrices = m_trees[host]->pose.matrices();
    return tree.hostNode && *tree.hostNode < matrices.size() ? root * matrices[*tree.hostNode]
                                                             : root;
}

Mat4 LegendsN64MovieScene::placementOf(usize index, s64 frame) {
    pose(frame);
    return placement(index);
}

void LegendsN64MovieScene::draw(RenderDevice& device, const Mat4& toTarget, s64 frame) {
    if (m_archive == nullptr) {
        return;
    }
    m_textures.seek(static_cast<u32>(std::clamp<s64>(frame, 0, s64{1} << 30)));
    pose(frame);
    const Mat4 clip = toTarget * viewProjection();
    const CameraFrame facing = CameraFrame::of(m_camera);
    const Vec3 eye = m_camera.position;
    const Vec3 ahead = m_camera.forward();
    struct Waiting {
        usize tree = 0;
        usize node = 0;
        f32 depth = 0.0f;
    };
    std::vector<Waiting> waiting;
    for (usize i = 0; i < m_trees.size(); ++i) {
        Tree& tree = *m_trees[i];
        if (!shown(tree, frame)) {
            continue;
        }
        const Mat4 model = placement(i);
        m_textures.apply(tree.model);
        const auto matrices = tree.pose.matrices();
        for (usize node = 0; node < tree.translucent.size(); ++node) {
            tree.model.setMeshAlpha(node, tree.translucent[node] ? 0.0f : 1.0f);
            if (tree.translucent[node] && node < matrices.size()) {
                const Vec3 at{model * matrices[node] * Vec4{0.0f, 0.0f, 0.0f, 1.0f}};
                waiting.push_back({i, node, glm::dot(at - eye, ahead)});
            }
        }
        tree.model.draw(device, clip, model, {}, matrices, &facing);
    }
    std::ranges::stable_sort(waiting, std::ranges::greater{}, &Waiting::depth);
    for (const Waiting& next : waiting) {
        Tree& tree = *m_trees[next.tree];
        for (usize node = 0; node < tree.translucent.size(); ++node) {
            tree.model.setMeshAlpha(node, node == next.node ? 1.0f : 0.0f);
        }
        tree.model.draw(device, clip, placement(next.tree), {}, tree.pose.matrices(), &facing);
    }
}

} // namespace gdl::game
