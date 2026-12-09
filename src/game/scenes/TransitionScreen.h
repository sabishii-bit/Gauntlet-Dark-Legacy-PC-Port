#pragma once

#include <filesystem>
#include <string_view>

#include "engine/assets/TextureSet.h"
#include "engine/core/Types.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"

namespace gdl::game {

/**
 * The picture that covers the play view between levels, as the original's does: it comes up
 * over two seconds from the moment the party's exit through a portal begins and stays while
 * the next level loads, which then cuts in over it (the original never fades it out). It
 * covers the view above the status boxes, which stay in sight.
 */
class TransitionScreen {
public:
    static constexpr std::string_view kTexture = "TRANSITION_SCREEN";
    static constexpr f32 kFadeInSeconds = 2.0f;  ///< the original's, leaving a level
    static constexpr f32 kFadeOutSeconds = 0.5f; ///< clearAway's, which no arrival uses
    static constexpr f32 kViewHeight = 320.0f;   ///< of the 384 rows: the rest is the boxes'

    enum class Phase : u8 { Off, ComingUp, Covering, Clearing };
    enum class Area : u8 { AboveStatus, FullScreen };
    struct State {
        Phase phase = Phase::Off;
        f32 opacity = 0;
        template <class Visitor>
        friend void visitNativeState(Visitor& visitor, const State& state) {
            visitor.template fields<2>(state);
        }
        bool operator==(const State&) const = default;
    };
    const State& state() const { return m_state; }
    void restoreLocal(const State& state) { m_state = state; }

    /** Finds the picture in the unpacked static archive; false (with a warning) without it,
     * in which case the screen covers the view in black. */
    bool load(RenderDevice& device, const std::filesystem::path& unpackedRoot);
    void release();

    /** Starts the picture coming up; covering() once it hides the view. */
    void comeUp();
    /** Puts the picture up at once, as a level opens under it. */
    void cover();
    /** Starts the picture clearing from wherever it stands. */
    void clearAway();
    void update(f32 seconds);

    Phase phase() const { return m_state.phase; }
    bool showing() const { return m_state.phase != Phase::Off; }
    bool covering() const { return m_state.phase == Phase::Covering; }
    /** How much of the view the picture hides, 0 to 1. */
    f32 opacity() const { return m_state.opacity; }

    /** Draws the picture over a view `width` across, on the canvas's virtual screen. */
    void draw(Canvas& canvas, f32 width, f32 height = 384.0f, Area area = Area::AboveStatus) const;
    /** Draw an authoritative opacity without running a local transition clock. */
    void drawOpacity(Canvas& canvas, f32 width, f32 height, f32 opacity,
                     Area area = Area::AboveStatus) const;

private:
    TextureSet m_textures;
    const Texture* m_picture = nullptr;
    State m_state;
};

} // namespace gdl::game
