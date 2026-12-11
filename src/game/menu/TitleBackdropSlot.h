#pragma once

#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "game/menu/TitleBackdrop.h"

namespace gdl {
class RenderDevice;
}

namespace gdl::game {

/**
 * The backdrop the title draws on: the one the settings chose, else Dark Legacy's. A backdrop
 * opens with the title and changes only when a step settles the slot, after the device has
 * idled, since the frames still in flight may draw with the backdrop let go; one that throws is
 * retired for the rest of the title's opening.
 */
class TitleBackdropSlot {
public:
    /** Lets go of what the slot held and opens backdrop `id` of `backdrops`; Dark Legacy's for
     * its own id, an id no offer names, a backdrop that does not open, or no catalog. The device
     * must hold nothing of the backdrops let go, as at the title's opening. */
    void open(TitleBackdrops* backdrops, std::string_view id, RenderDevice& device);
    /** Whether a step must settle the slot: `id` is not the one last asked for, or a backdrop
     * retired in a frame waits to be let go. */
    bool unsettled(std::string_view id) const;
    /** Lets a retired backdrop go and follows a changed id as open() does. The caller has waited
     * for the device to idle, since a backdrop let go may have drawn the frames still in
     * flight. */
    void settle(std::string_view id, RenderDevice& device);
    /** The backdrop to draw with now. */
    TitleBackdrop& backdrop(TitleBackdrop& darkLegacy);
    /** Runs one of the backdrop's calls on backdrop(); true when the backdrop it ran on is kept.
     * The first exception an expansion's backdrop throws retires it for the rest of the title's
     * opening with one log line, that call going no further, and gives false; Dark Legacy's
     * takes the next. What Dark Legacy's own backdrop throws goes on. */
    template <class Call> bool run(TitleBackdrop& darkLegacy, Call&& call) {
        if (m_backdrop == nullptr) {
            std::forward<Call>(call)(darkLegacy);
            return true;
        }
        try {
            std::forward<Call>(call)(*m_backdrop);
        } catch (const std::exception& error) {
            retire(error);
            return false;
        }
        return true;
    }
    /** The id of the backdrop drawn now. */
    std::string_view shown() const;
    /** Whether the slot holds a backdrop besides Dark Legacy's, drawn or retired: the device must
     * idle before it is let go. */
    bool holding() const { return m_backdrop != nullptr || m_retired != nullptr; }
    /** Lets every backdrop go, and the catalog. */
    void close();

private:
    /** The backdrop last asked for; none for Dark Legacy's. */
    std::unique_ptr<TitleBackdrop> openAsked(RenderDevice& device);
    void retire(const std::exception& error);

    TitleBackdrops* m_backdrops = nullptr;
    std::string m_id;                          ///< the id last asked for, opened or not
    std::unique_ptr<TitleBackdrop> m_backdrop; ///< none: Dark Legacy's
    std::unique_ptr<TitleBackdrop> m_retired;  ///< one that threw, kept until a step lets it go
};

} // namespace gdl::game
