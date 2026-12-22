#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"
#include "engine/render/Image.h"
#include "engine/ui/TextPainter.h"

#include "game/widgets/OptionMenu.h"

namespace gdl::game {

struct ScrollStyle {
    template <class Visitor>
    friend void visitNativeState(Visitor& visitor, const ScrollStyle& value) {
        visitor.template fields<3>(value);
    }
    s32 hold = 15;
    s32 lifetime = 0;
    s32 tint = -1;
    bool operator==(const ScrollStyle&) const = default;
};

struct DialoguePage {
    template <class Visitor>
    friend void visitNativeState(Visitor& visitor, const DialoguePage& value) {
        visitor.template fields<5>(value);
    }
    std::vector<std::string> lines;
    Rect area;
    s32 textTop = 0;
    s32 promptY = 0;
    s32 tint = -1;
};

/** Optional native modal skin. Resources are prepared at level load and borrowed
 * by the shared paging/input controller; drawing never uploads or changes state. */
class DialoguePresentation {
public:
    virtual ~DialoguePresentation() = default;
    virtual const TextPainter& text() const = 0;
    virtual bool burnBackdrop([[maybe_unused]] const DialoguePage& page,
                              [[maybe_unused]] Image& image, [[maybe_unused]] Rect& area) const {
        return false;
    }
    /** Optional matching art for resident-topic menus; pause/settings keep their usual skin. */
    virtual const MenuTextures* menuTextures() const { return nullptr; }
    virtual const TextPainter& menuText() const { return text(); }
    virtual std::optional<MenuDefinition> nativeTopics(std::string_view /*title*/,
                                                       std::span<const MenuItem> /*topics*/) const {
        return {};
    }
    /** Optional native layout of a list of choices opened from a topic, under the topic menu's
     * `title`: the topic menu's own unless a look sets its last topic apart. */
    virtual std::optional<MenuDefinition> nativeChoices(std::string_view title,
                                                        std::span<const MenuItem> choices) const {
        return nativeTopics(title, choices);
    }
    /** Optional native backdrop/title draw. True replaces the ordinary single-image backdrop. */
    virtual bool drawTopicsBackdrop(Canvas& /*canvas*/, const OptionMenu& /*menu*/,
                                    std::string_view /*title*/) const {
        return false;
    }
    virtual f32 scale() const = 0;
    virtual s32 textWidth() const = 0;
    virtual usize linesPerPage() const = 0;
    virtual DialoguePage layout(std::string_view page, f32 scale,
                                std::string_view prompt) const = 0;
    virtual void draw(Canvas& canvas, const DialoguePage& page, f32 scale, std::string_view prompt,
                      u8 promptAlpha) const = 0;
};

} // namespace gdl::game
