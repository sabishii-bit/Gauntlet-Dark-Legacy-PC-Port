#include "engine/audio/ClipStream.h"

#include <algorithm>
#include <span>
#include <utility>

namespace gdl {

ClipStream::ClipStream(SoundClip clip) : m_clip(std::move(clip)) {}

AudioStreamDesc ClipStream::desc() const {
    return {.sampleRate = m_clip.sampleRate, .channels = m_clip.channels};
}

bool ClipStream::read(std::vector<f32>& out, usize frames) {
    const usize count = std::min(frames, m_clip.frames() - m_cursor);
    const auto samples =
        std::span{m_clip.samples}.subspan(m_cursor * m_clip.channels, count * m_clip.channels);
    out.insert(out.end(), samples.begin(), samples.end());
    m_cursor += count;
    return count != 0;
}

void ClipStream::rewind() {
    m_cursor = 0;
}

} // namespace gdl
