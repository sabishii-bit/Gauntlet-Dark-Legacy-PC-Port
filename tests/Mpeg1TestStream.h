#pragma once

#include <array>
#include <bit>
#include <cstdlib>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::test {

/** Writes MPEG-1 video a bit at a time, for streams small enough to check by hand. The code
 * words are those of ISO/IEC 11172-2 annex B, spelled out where a test writes them. */
class Mpeg1Writer {
public:
    void bits(std::string_view pattern) {
        for (const char bit : pattern) {
            put(bit == '1');
        }
    }
    void number(u32 value, u32 count) {
        for (u32 i = count; i-- > 0;) {
            put(((value >> i) & 1U) != 0);
        }
    }
    void startCode(u8 code) {
        while (m_used != 0) {
            put(false);
        }
        for (const u8 byte : {u8{0}, u8{0}, u8{1}, code}) {
            m_bytes.push_back(byte);
        }
    }

    /** A sequence header: thirty pictures a second and the format's own quantizer matrices. */
    void sequence(u32 width, u32 height) {
        startCode(0xb3);
        number(width, 12);
        number(height, 12);
        number(1, 4);        // square pixels
        number(5, 4);        // 30 pictures a second
        number(0x3ffff, 18); // bit rate
        number(1, 1);
        number(20, 10); // buffer size
        bits("000");    // unconstrained, neither matrix sent
    }
    /** A picture header: 1 intra, 2 predicted, 3 bidirectional; vectors in half pixels. */
    void picture(u32 type, u32 codeSize = 1) {
        startCode(0x00);
        number(0, 10);
        number(type, 3);
        number(0xffff, 16);
        for (u32 direction = 1; direction < type; ++direction) {
            number(0, 1);
            number(codeSize, 3);
        }
        number(0, 1);
    }
    void slice(u32 row, u32 quantizer) {
        startCode(static_cast<u8>(row));
        number(quantizer, 5);
        number(0, 1);
    }

    /** An intra block's first coefficient: its step, in levels of grey, from the block of its
     * plane before it (128 at a slice's start). */
    void dc(s32 step, bool luma) {
        constexpr std::array<std::string_view, 9> kLumaSizes{
            "100", "00", "01", "101", "110", "1110", "11110", "111110", "1111110"};
        constexpr std::array<std::string_view, 9> kChromaSizes{
            "00", "01", "10", "110", "1110", "11110", "111110", "1111110", "11111110"};
        const auto size = static_cast<u32>(std::bit_width(static_cast<u32>(std::abs(step))));
        bits((luma ? kLumaSizes : kChromaSizes)[size]);
        if (size != 0) {
            number(static_cast<u32>(step > 0 ? step : step + (1 << size) - 1), size);
        }
    }
    void endBlock() { bits("10"); }
    /** The six blocks of an intra macroblock of one colour, each plane stepping from the
     * macroblock before; the address increment and the type come before it. */
    void flatBlocks(s32 lumaStep, s32 blueStep = 0, s32 redStep = 0) {
        for (u32 block = 0; block < 4; ++block) {
            dc(block == 0 ? lumaStep : 0, true);
            endBlock();
        }
        dc(blueStep, false);
        endBlock();
        dc(redStep, false);
        endBlock();
    }

    std::vector<u8> take() {
        while (m_used != 0) {
            put(false);
        }
        return std::move(m_bytes);
    }

private:
    void put(bool bit) {
        if (m_used == 0) {
            m_bytes.push_back(0);
        }
        if (bit) {
            m_bytes.back() |= static_cast<u8>(0x80U >> m_used);
        }
        m_used = (m_used + 1) % 8;
    }

    std::vector<u8> m_bytes;
    u32 m_used = 0; ///< bits taken of the last byte
};

/** A stream of `pictures` intra pictures of one 16 by 16 macroblock, the first of luma 40 and
 * each after it 10 brighter. */
inline std::vector<u8> mpeg1GreyRamp(u32 pictures) {
    Mpeg1Writer stream;
    stream.sequence(16, 16);
    for (u32 i = 0; i < pictures; ++i) {
        stream.picture(1);
        stream.slice(1, 4);
        stream.bits("1"); // the next macroblock
        stream.bits("1"); // intra
        stream.flatBlocks(40 + 10 * static_cast<s32>(i) - 128);
    }
    return stream.take();
}

} // namespace gdl::test
