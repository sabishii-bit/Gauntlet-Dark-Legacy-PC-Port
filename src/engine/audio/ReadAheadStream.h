#pragma once

#include <memory>
#include <vector>

#include "engine/audio/AudioStream.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"

namespace gdl {

/** A source whose opening can be decoded before it plays, so that a voice starting it later
 * finds that much ready and decodes nothing as it starts; past it, it reads on from the source
 * as the voice goes. */
class ReadAheadStream final : public StreamSource {
public:
    explicit ReadAheadStream(std::shared_ptr<StreamSource> source);

    /** The source's rate and channels. */
    AudioStreamDesc desc() const override;
    /** Decodes the opening up to `seconds` in, a sixtieth of a second at a time as a player
     * feeds a voice, unless already done since the start; nothing for a source without a rate. */
    void readAhead(f64 seconds);
    /** Serves what was read ahead first, then reads on from the source. */
    bool read(std::vector<f32>& out, usize frames) override;
    /** Starts the source over, forgetting what was read ahead. */
    void rewind() override;
    /** The frames read ahead and not yet served. */
    usize framesAhead() const;

private:
    std::shared_ptr<StreamSource> m_source;
    std::vector<f32> m_ahead; ///< the opening, interleaved
    usize m_served = 0;       ///< samples of m_ahead already served
    bool m_readAhead = false; ///< the opening has been read since the start
    bool m_ended = false;     ///< the source ran out while its opening was read
};

} // namespace gdl
