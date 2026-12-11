#pragma once

#include <vector>

#include "engine/audio/AudioStream.h"
#include "engine/audio/SoundClip.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

namespace gdl {

/** A decoded clip played as a stream. It owns its samples, so it outlives whatever decoded
 * them. */
class ClipStream final : public StreamSource {
public:
    explicit ClipStream(SoundClip clip);

    /** The clip's rate and channels. */
    AudioStreamDesc desc() const override;
    bool read(std::vector<f32>& out, usize frames) override;
    void rewind() override;

private:
    SoundClip m_clip;
    usize m_cursor = 0; ///< the next frame to read
};

} // namespace gdl
