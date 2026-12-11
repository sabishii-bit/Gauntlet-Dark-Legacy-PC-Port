#include "engine/audio/ReadAheadStream.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace gdl {

namespace {
/** How many pieces a second is read in, as SoundPlayer feeds a voice. */
constexpr u32 kPiecesPerSecond = 60;
} // namespace

ReadAheadStream::ReadAheadStream(std::shared_ptr<StreamSource> source)
    : m_source(std::move(source)) {}

AudioStreamDesc ReadAheadStream::desc() const {
    return m_source->desc();
}

void ReadAheadStream::readAhead(f64 seconds) {
    const AudioStreamDesc format = desc();
    if (m_readAhead || format.sampleRate == 0 || format.channels == 0) {
        return;
    }
    m_readAhead = true;
    const usize piece = std::max<usize>(format.sampleRate / kPiecesPerSecond, 1);
    const f64 wanted = seconds * format.sampleRate * format.channels;
    while (static_cast<f64>(m_ahead.size()) < wanted) {
        const usize before = m_ahead.size();
        if (!m_source->read(m_ahead, piece)) {
            m_ended = true;
            break;
        }
        if (m_ahead.size() == before) {
            break; // nothing came, though more may: the rest is read as the voice goes
        }
    }
}

bool ReadAheadStream::read(std::vector<f32>& out, usize frames) {
    if (m_served < m_ahead.size()) {
        const usize channels = std::max<usize>(desc().channels, 1);
        const usize count = std::min(frames * channels, m_ahead.size() - m_served);
        const auto from = m_ahead.begin() + static_cast<std::ptrdiff_t>(m_served);
        out.insert(out.end(), from, from + static_cast<std::ptrdiff_t>(count));
        m_served += count;
        if (m_served == m_ahead.size()) {
            m_ahead = std::vector<f32>(); // all served: its memory goes
            m_served = 0;
        }
        return true;
    }
    if (m_ended) {
        return false;
    }
    return m_source->read(out, frames);
}

void ReadAheadStream::rewind() {
    m_ahead.clear();
    m_served = 0;
    m_readAhead = false;
    m_ended = false;
    m_source->rewind();
}

usize ReadAheadStream::framesAhead() const {
    return (m_ahead.size() - m_served) / std::max<usize>(desc().channels, 1);
}

} // namespace gdl
