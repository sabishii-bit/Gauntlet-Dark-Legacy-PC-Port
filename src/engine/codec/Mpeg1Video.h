#pragma once

#include <array>
#include <span>
#include <vector>

#include "engine/core/Types.h"
#include "engine/render/Image.h"

namespace gdl {

class Mpeg1BitReader;

/** One plane of a decoded picture, padded out to whole macroblocks. */
struct Mpeg1Plane {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> pixels;
};

/** A decoded picture: luma at full size, the two colour differences at half each way. */
struct Mpeg1Picture {
    Mpeg1Plane luma;
    Mpeg1Plane blue;
    Mpeg1Plane red;
};

/**
 * Decoder for an MPEG-1 video elementary stream (ISO/IEC 11172-2): intra, predicted and
 * bidirectional pictures, handed out in the order they are shown.
 */
class Mpeg1VideoDecoder {
public:
    /** Reads the stream's first sequence header; throws FormatError when it has none. */
    explicit Mpeg1VideoDecoder(std::vector<u8> stream);

    /** Whether `bytes` open with a sequence header's start code. */
    static bool startsStream(std::span<const u8> bytes);

    u32 width() const { return m_width; }
    u32 height() const { return m_height; }
    f64 framesPerSecond() const { return m_framesPerSecond; }
    /** The stream's pictures, counted by their start codes. */
    u32 pictureCount() const { return m_pictureCount; }

    /** Decodes the next picture to show into frame() and picture(); false once the stream has
     * no more. Throws FormatError on a picture it cannot read, which is then passed over. */
    bool decodeNext();

    /** The picture last shown, as RGBA at the stream's own size. */
    const Image& frame() const { return m_frame; }
    /** The same picture's planes. */
    const Mpeg1Picture& picture() const { return m_pictures[m_shown]; }

private:
    using BitReader = Mpeg1BitReader;
    enum class PictureType : u8 { Intra = 1, Predicted = 2, Bidirectional = 3 };
    struct Vector {
        s32 right = 0;
        s32 down = 0;
    };
    /** One direction's motion: the vector carried from macroblock to macroblock, how far a
     * step of its code reaches, and whether it counts whole pixels. */
    struct Motion {
        Vector vector;
        u32 codeSize = 1;
        bool fullPixel = false;
        bool used = false; ///< the last macroblock predicted from this direction
    };

    void readSequenceHeader(BitReader& in);
    bool decodePicture(BitReader& in);
    void decodeSlices(BitReader& in);
    void decodeSlice(BitReader& in, u32 row);
    void decodeMacroblock(BitReader& in, u32 address);
    void skipMacroblock(u32 address);
    static void readMotion(BitReader& in, Motion& motion);
    void predict(u32 address);
    void predictFrom(const Mpeg1Picture& reference, const Motion& motion, u32 address,
                     bool average);
    void decodeBlock(BitReader& in, u32 address, u32 block, bool intra);
    void resetDc();
    void show(usize picture);

    std::vector<u8> m_stream;
    usize m_position = 0; ///< the byte the next picture is looked for from
    u32 m_width = 0;
    u32 m_height = 0;
    u32 m_blocksWide = 0; ///< in macroblocks
    u32 m_blocksHigh = 0;
    f64 m_framesPerSecond = 0.0;
    u32 m_pictureCount = 0;
    std::array<u8, 64> m_intraMatrix{};
    std::array<u8, 64> m_interMatrix{};

    std::array<Mpeg1Picture, 3> m_pictures;
    usize m_between = 0;  ///< where a bidirectional picture is decoded
    usize m_forward = 1;  ///< the earlier reference
    usize m_backward = 2; ///< the later reference, shown once the pictures before it are
    usize m_target = 0;   ///< the picture being decoded
    usize m_shown = 0;
    u32 m_references = 0; ///< reference pictures decoded so far, counted to two
    bool m_backwardPending = false;
    Image m_frame;

    PictureType m_type = PictureType::Intra;
    u32 m_quantizer = 1;
    Motion m_forwardMotion;
    Motion m_backwardMotion;
    s32 m_dcLuma = 0;
    s32 m_dcBlue = 0;
    s32 m_dcRed = 0;
};

} // namespace gdl
