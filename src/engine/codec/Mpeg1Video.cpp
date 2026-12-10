#include "engine/codec/Mpeg1Video.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <utility>

#include "engine/core/Error.h"

namespace gdl {

/** Reads an MPEG stream a bit at a time, most significant first; past its end every bit is 0. */
class Mpeg1BitReader {
public:
    Mpeg1BitReader(std::span<const u8> data, usize byte) : m_data(data), m_bit(byte * 8) {}

    /** The first whole byte not yet read from. */
    usize byte() const { return (m_bit + 7) / 8; }
    bool overrun() const { return m_bit > m_data.size() * 8; }

    /** The next `count` bits, 1 to 24 of them, left in place. */
    u32 peek(u32 count) const {
        const usize at = m_bit / 8;
        u32 window = 0;
        for (usize i = 0; i < 4; ++i) {
            window = (window << 8U) | (at + i < m_data.size() ? u32{m_data[at + i]} : 0U);
        }
        return (window << (m_bit % 8)) >> (32 - count);
    }
    void skip(usize count) { m_bit += count; }
    u32 read(u32 count) {
        const u32 value = peek(count);
        skip(count);
        return value;
    }
    bool flag() { return read(1) != 0; }

    /** Moves just past the next start code and gives its value; nothing when none is left. */
    std::optional<u8> nextStartCode() {
        for (usize at = byte(); at + 3 < m_data.size(); ++at) {
            if (m_data[at] == 0 && m_data[at + 1] == 0 && m_data[at + 2] == 1) {
                m_bit = (at + 4) * 8;
                return m_data[at + 3];
            }
        }
        m_bit = m_data.size() * 8;
        return std::nullopt;
    }
    void seekByte(usize byte) { m_bit = byte * 8; }

private:
    std::span<const u8> m_data;
    usize m_bit;
};

namespace {

constexpr u8 kPictureCode = 0x00;
constexpr u8 kFirstSliceCode = 0x01;
constexpr u8 kLastSliceCode = 0xaf;
constexpr u8 kSequenceCode = 0xb3;
constexpr usize kStartCodeSize = 4;
constexpr u32 kMacroblockSize = 16;
constexpr u32 kBlockSize = 8;
constexpr u32 kMaxSide = 2048;
constexpr s32 kDcReset = 1024; ///< mid grey, the prediction a slice or a predicted block leaves
constexpr u32 kEndOfSliceBits = 23;

// What a macroblock's type says it carries.
constexpr u32 kQuantizer = 1;
constexpr u32 kForward = 2;
constexpr u32 kBackward = 4;
constexpr u32 kPattern = 8;
constexpr u32 kIntra = 16;

constexpr s16 kIncrementStuffing = 34;
constexpr s16 kIncrementEscape = 35;
constexpr u32 kIncrementEscapeSize = 33;
constexpr s16 kEndOfBlock = -1;
constexpr s16 kCoefficientEscape = -2;
constexpr u32 kRunShift = 6;
constexpr u32 kLevelMask = 63;

/** One variable-length code: its bits, how many they are, and what they stand for. */
struct Code {
    u16 bits;
    u8 length;
    s16 value;
};

constexpr s16 runLevel(u32 run, u32 level) {
    return static_cast<s16>((run << kRunShift) | level);
}

constexpr s16 carries(u32 flags) {
    return static_cast<s16>(flags);
}

constexpr s32 signOf(s32 value) {
    return value > 0 ? 1 : (value < 0 ? -1 : 0);
}

// The code tables of ISO/IEC 11172-2 annex B.

/** B.1, the macroblock address increment. */
constexpr std::array<Code, 35> kIncrementCodes{{
    {0b1, 1, 1},
    {0b011, 3, 2},
    {0b010, 3, 3},
    {0b0011, 4, 4},
    {0b0010, 4, 5},
    {0b00011, 5, 6},
    {0b00010, 5, 7},
    {0b0000111, 7, 8},
    {0b0000110, 7, 9},
    {0b00001011, 8, 10},
    {0b00001010, 8, 11},
    {0b00001001, 8, 12},
    {0b00001000, 8, 13},
    {0b00000111, 8, 14},
    {0b00000110, 8, 15},
    {0b0000010111, 10, 16},
    {0b0000010110, 10, 17},
    {0b0000010101, 10, 18},
    {0b0000010100, 10, 19},
    {0b0000010011, 10, 20},
    {0b0000010010, 10, 21},
    {0b00000100011, 11, 22},
    {0b00000100010, 11, 23},
    {0b00000100001, 11, 24},
    {0b00000100000, 11, 25},
    {0b00000011111, 11, 26},
    {0b00000011110, 11, 27},
    {0b00000011101, 11, 28},
    {0b00000011100, 11, 29},
    {0b00000011011, 11, 30},
    {0b00000011010, 11, 31},
    {0b00000011001, 11, 32},
    {0b00000011000, 11, 33},
    {0b00000001111, 11, kIncrementStuffing},
    {0b00000001000, 11, kIncrementEscape},
}};
constexpr usize kIncrementValues = 33;

/** B.2a to B.2c, the macroblock type in an intra, a predicted and a bidirectional picture. */
constexpr std::array<Code, 2> kIntraTypeCodes{{
    {0b1, 1, carries(kIntra)},
    {0b01, 2, carries(kIntra | kQuantizer)},
}};
constexpr std::array<Code, 7> kPredictedTypeCodes{{
    {0b1, 1, carries(kForward | kPattern)},
    {0b01, 2, carries(kPattern)},
    {0b001, 3, carries(kForward)},
    {0b00011, 5, carries(kIntra)},
    {0b00010, 5, carries(kQuantizer | kForward | kPattern)},
    {0b00001, 5, carries(kQuantizer | kPattern)},
    {0b000001, 6, carries(kQuantizer | kIntra)},
}};
constexpr std::array<Code, 11> kBidirectionalTypeCodes{{
    {0b10, 2, carries(kForward | kBackward)},
    {0b11, 2, carries(kForward | kBackward | kPattern)},
    {0b010, 3, carries(kBackward)},
    {0b011, 3, carries(kBackward | kPattern)},
    {0b0010, 4, carries(kForward)},
    {0b0011, 4, carries(kForward | kPattern)},
    {0b00011, 5, carries(kIntra)},
    {0b00010, 5, carries(kQuantizer | kForward | kBackward | kPattern)},
    {0b000011, 6, carries(kQuantizer | kForward | kPattern)},
    {0b000010, 6, carries(kQuantizer | kBackward | kPattern)},
    {0b000001, 6, carries(kQuantizer | kIntra)},
}};

/** B.3, which of a macroblock's six blocks are coded. */
constexpr std::array<Code, 63> kPatternCodes{{
    {0b111, 3, 60},       {0b1101, 4, 4},       {0b1100, 4, 8},       {0b1011, 4, 16},
    {0b1010, 4, 32},      {0b10011, 5, 12},     {0b10010, 5, 48},     {0b10001, 5, 20},
    {0b10000, 5, 40},     {0b01111, 5, 28},     {0b01110, 5, 44},     {0b01101, 5, 52},
    {0b01100, 5, 56},     {0b01011, 5, 1},      {0b01010, 5, 61},     {0b01001, 5, 2},
    {0b01000, 5, 62},     {0b001111, 6, 24},    {0b001110, 6, 36},    {0b001101, 6, 3},
    {0b001100, 6, 63},    {0b0010111, 7, 5},    {0b0010110, 7, 9},    {0b0010101, 7, 17},
    {0b0010100, 7, 33},   {0b0010011, 7, 6},    {0b0010010, 7, 10},   {0b0010001, 7, 18},
    {0b0010000, 7, 34},   {0b00011111, 8, 7},   {0b00011110, 8, 11},  {0b00011101, 8, 19},
    {0b00011100, 8, 35},  {0b00011011, 8, 13},  {0b00011010, 8, 49},  {0b00011001, 8, 21},
    {0b00011000, 8, 41},  {0b00010111, 8, 14},  {0b00010110, 8, 50},  {0b00010101, 8, 22},
    {0b00010100, 8, 42},  {0b00010011, 8, 15},  {0b00010010, 8, 51},  {0b00010001, 8, 23},
    {0b00010000, 8, 43},  {0b00001111, 8, 25},  {0b00001110, 8, 37},  {0b00001101, 8, 26},
    {0b00001100, 8, 38},  {0b00001011, 8, 29},  {0b00001010, 8, 45},  {0b00001001, 8, 53},
    {0b00001000, 8, 57},  {0b00000111, 8, 30},  {0b00000110, 8, 46},  {0b00000101, 8, 54},
    {0b00000100, 8, 58},  {0b000000111, 9, 31}, {0b000000110, 9, 47}, {0b000000101, 9, 55},
    {0b000000100, 9, 59}, {0b000000011, 9, 27}, {0b000000010, 9, 39},
}};

/** B.5a and B.5b, how many bits an intra block's DC difference takes. */
constexpr std::array<Code, 9> kLumaDcSizeCodes{{
    {0b100, 3, 0},
    {0b00, 2, 1},
    {0b01, 2, 2},
    {0b101, 3, 3},
    {0b110, 3, 4},
    {0b1110, 4, 5},
    {0b11110, 5, 6},
    {0b111110, 6, 7},
    {0b1111110, 7, 8},
}};
constexpr std::array<Code, 9> kChromaDcSizeCodes{{
    {0b00, 2, 0},
    {0b01, 2, 1},
    {0b10, 2, 2},
    {0b110, 3, 3},
    {0b1110, 4, 4},
    {0b11110, 5, 5},
    {0b111110, 6, 6},
    {0b1111110, 7, 7},
    {0b11111110, 8, 8},
}};

/** B.5c to B.5g, a run of zero coefficients and the level after it, without the sign bit that
 * follows each. The table's first code is the form a coefficient takes after a block's first. */
constexpr std::array<Code, 113> kCoefficientCodes{{
    {0b10, 2, kEndOfBlock},
    {0b000001, 6, kCoefficientEscape},
    // run 0, levels 1 to 40
    {0x03, 2, runLevel(0, 1)},
    {0x04, 4, runLevel(0, 2)},
    {0x05, 5, runLevel(0, 3)},
    {0x06, 7, runLevel(0, 4)},
    {0x26, 8, runLevel(0, 5)},
    {0x21, 8, runLevel(0, 6)},
    {0x0a, 10, runLevel(0, 7)},
    {0x1d, 12, runLevel(0, 8)},
    {0x18, 12, runLevel(0, 9)},
    {0x13, 12, runLevel(0, 10)},
    {0x10, 12, runLevel(0, 11)},
    {0x1a, 13, runLevel(0, 12)},
    {0x19, 13, runLevel(0, 13)},
    {0x18, 13, runLevel(0, 14)},
    {0x17, 13, runLevel(0, 15)},
    {0x1f, 14, runLevel(0, 16)},
    {0x1e, 14, runLevel(0, 17)},
    {0x1d, 14, runLevel(0, 18)},
    {0x1c, 14, runLevel(0, 19)},
    {0x1b, 14, runLevel(0, 20)},
    {0x1a, 14, runLevel(0, 21)},
    {0x19, 14, runLevel(0, 22)},
    {0x18, 14, runLevel(0, 23)},
    {0x17, 14, runLevel(0, 24)},
    {0x16, 14, runLevel(0, 25)},
    {0x15, 14, runLevel(0, 26)},
    {0x14, 14, runLevel(0, 27)},
    {0x13, 14, runLevel(0, 28)},
    {0x12, 14, runLevel(0, 29)},
    {0x11, 14, runLevel(0, 30)},
    {0x10, 14, runLevel(0, 31)},
    {0x18, 15, runLevel(0, 32)},
    {0x17, 15, runLevel(0, 33)},
    {0x16, 15, runLevel(0, 34)},
    {0x15, 15, runLevel(0, 35)},
    {0x14, 15, runLevel(0, 36)},
    {0x13, 15, runLevel(0, 37)},
    {0x12, 15, runLevel(0, 38)},
    {0x11, 15, runLevel(0, 39)},
    {0x10, 15, runLevel(0, 40)},
    // run 1, levels 1 to 18
    {0x03, 3, runLevel(1, 1)},
    {0x06, 6, runLevel(1, 2)},
    {0x25, 8, runLevel(1, 3)},
    {0x0c, 10, runLevel(1, 4)},
    {0x1b, 12, runLevel(1, 5)},
    {0x16, 13, runLevel(1, 6)},
    {0x15, 13, runLevel(1, 7)},
    {0x1f, 15, runLevel(1, 8)},
    {0x1e, 15, runLevel(1, 9)},
    {0x1d, 15, runLevel(1, 10)},
    {0x1c, 15, runLevel(1, 11)},
    {0x1b, 15, runLevel(1, 12)},
    {0x1a, 15, runLevel(1, 13)},
    {0x19, 15, runLevel(1, 14)},
    {0x13, 16, runLevel(1, 15)},
    {0x12, 16, runLevel(1, 16)},
    {0x11, 16, runLevel(1, 17)},
    {0x10, 16, runLevel(1, 18)},
    // runs 2 to 16, levels from 1
    {0x05, 4, runLevel(2, 1)},
    {0x04, 7, runLevel(2, 2)},
    {0x0b, 10, runLevel(2, 3)},
    {0x14, 12, runLevel(2, 4)},
    {0x14, 13, runLevel(2, 5)},
    {0x07, 5, runLevel(3, 1)},
    {0x24, 8, runLevel(3, 2)},
    {0x1c, 12, runLevel(3, 3)},
    {0x13, 13, runLevel(3, 4)},
    {0x06, 5, runLevel(4, 1)},
    {0x0f, 10, runLevel(4, 2)},
    {0x12, 12, runLevel(4, 3)},
    {0x07, 6, runLevel(5, 1)},
    {0x09, 10, runLevel(5, 2)},
    {0x12, 13, runLevel(5, 3)},
    {0x05, 6, runLevel(6, 1)},
    {0x1e, 12, runLevel(6, 2)},
    {0x14, 16, runLevel(6, 3)},
    {0x04, 6, runLevel(7, 1)},
    {0x15, 12, runLevel(7, 2)},
    {0x07, 7, runLevel(8, 1)},
    {0x11, 12, runLevel(8, 2)},
    {0x05, 7, runLevel(9, 1)},
    {0x11, 13, runLevel(9, 2)},
    {0x27, 8, runLevel(10, 1)},
    {0x10, 13, runLevel(10, 2)},
    {0x23, 8, runLevel(11, 1)},
    {0x1a, 16, runLevel(11, 2)},
    {0x22, 8, runLevel(12, 1)},
    {0x19, 16, runLevel(12, 2)},
    {0x20, 8, runLevel(13, 1)},
    {0x18, 16, runLevel(13, 2)},
    {0x0e, 10, runLevel(14, 1)},
    {0x17, 16, runLevel(14, 2)},
    {0x0d, 10, runLevel(15, 1)},
    {0x16, 16, runLevel(15, 2)},
    {0x08, 10, runLevel(16, 1)},
    {0x15, 16, runLevel(16, 2)},
    // runs 17 to 31, level 1
    {0x1f, 12, runLevel(17, 1)},
    {0x1a, 12, runLevel(18, 1)},
    {0x19, 12, runLevel(19, 1)},
    {0x17, 12, runLevel(20, 1)},
    {0x16, 12, runLevel(21, 1)},
    {0x1f, 13, runLevel(22, 1)},
    {0x1e, 13, runLevel(23, 1)},
    {0x1d, 13, runLevel(24, 1)},
    {0x1c, 13, runLevel(25, 1)},
    {0x1b, 13, runLevel(26, 1)},
    {0x1f, 16, runLevel(27, 1)},
    {0x1e, 16, runLevel(28, 1)},
    {0x1d, 16, runLevel(29, 1)},
    {0x1c, 16, runLevel(30, 1)},
    {0x1b, 16, runLevel(31, 1)},
}};

/** The order a block's coefficients are sent in, as places in the block read row by row. */
constexpr std::array<u8, 64> kZigzag{
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/** The intra quantizer matrix a sequence uses when it sends none. */
constexpr std::array<u8, 64> kDefaultIntraMatrix{
    8,  16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34,
    34, 38, 22, 22, 26, 27, 29, 34, 37, 40, 22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32,
    35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83,
};
constexpr u8 kDefaultInterWeight = 16;

/** Pictures a second by the sequence header's rate code; code 0 is not one. */
constexpr std::array<f64, 9> kPictureRates{
    0.0, 24000.0 / 1001.0, 24.0, 25.0, 30000.0 / 1001.0, 30.0, 50.0, 60000.0 / 1001.0, 60.0,
};

/** Decodes one table's codes by looking up as many bits as its longest code has. */
class CodeTable {
public:
    CodeTable(std::span<const Code> codes, u32 width)
        : m_width(width), m_entries(usize{1} << width) {
        for (const Code& code : codes) {
            const u32 spare = width - code.length;
            const auto first = m_entries.begin() + (std::ptrdiff_t{code.bits} << spare);
            std::fill_n(first, usize{1} << spare, Entry{code.value, code.length});
        }
    }

    s32 read(Mpeg1BitReader& in) const {
        const Entry entry = m_entries[in.peek(m_width)];
        if (entry.length == 0) {
            throw FormatError("MPEG-1 video holds a code no table has");
        }
        in.skip(entry.length);
        return entry.value;
    }

private:
    struct Entry {
        s16 value = 0;
        u8 length = 0;
    };
    u32 m_width;
    std::vector<Entry> m_entries;
};

/** B.4, a motion vector's step: B.1's code for twice its size, the last bit its direction. */
std::array<Code, kIncrementValues> motionCodes() {
    std::array<Code, kIncrementValues> codes{};
    for (usize i = 0; i < codes.size(); ++i) {
        const Code& from = kIncrementCodes[i];
        const s32 step = from.value / 2;
        codes[i] =
            Code{from.bits, from.length, static_cast<s16>(from.value % 2 == 0 ? -step : step)};
    }
    return codes;
}

struct Tables {
    CodeTable increment{kIncrementCodes, 11};
    CodeTable motion{motionCodes(), 11};
    CodeTable intraType{kIntraTypeCodes, 2};
    CodeTable predictedType{kPredictedTypeCodes, 6};
    CodeTable bidirectionalType{kBidirectionalTypeCodes, 6};
    CodeTable pattern{kPatternCodes, 9};
    CodeTable lumaDcSize{kLumaDcSizeCodes, 7};
    CodeTable chromaDcSize{kChromaDcSizeCodes, 8};
    CodeTable coefficient{kCoefficientCodes, 16};
};

const Tables& tables() {
    static const Tables kTables;
    return kTables;
}

u8 clampToByte(s32 value) {
    return static_cast<u8>(std::clamp(value, 0, 255));
}

/** One pass of the eight-point inverse cosine transform, over the eight values `stride`
 * apart from `first`: a row or a column of a block. */
void inverseTransform8(std::array<f32, 64>& values, usize first, usize stride) {
    // cos(n * pi / 16)
    constexpr f32 kC1 = 0.98078528f;
    constexpr f32 kC2 = 0.92387953f;
    constexpr f32 kC3 = 0.83146961f;
    constexpr f32 kC4 = 0.70710678f;
    constexpr f32 kC5 = 0.55557023f;
    constexpr f32 kC6 = 0.38268343f;
    constexpr f32 kC7 = 0.19509032f;

    const auto at = [&](usize i) -> f32& { return values[first + i * stride]; };
    const f32 middle = (at(0) + at(4)) * kC4;
    const f32 difference = (at(0) - at(4)) * kC4;
    const f32 low = at(2) * kC2 + at(6) * kC6;
    const f32 high = at(2) * kC6 - at(6) * kC2;
    const std::array<f32, 4> even{middle + low, difference + high, difference - high, middle - low};
    const std::array<f32, 4> odd{
        at(1) * kC1 + at(3) * kC3 + at(5) * kC5 + at(7) * kC7,
        at(1) * kC3 - at(3) * kC7 - at(5) * kC1 - at(7) * kC5,
        at(1) * kC5 - at(3) * kC1 + at(5) * kC7 + at(7) * kC3,
        at(1) * kC7 - at(3) * kC5 + at(5) * kC3 - at(7) * kC1,
    };
    for (usize i = 0; i < 4; ++i) {
        at(i) = (even[i] + odd[i]) * 0.5f;
        at(7 - i) = (even[i] - odd[i]) * 0.5f;
    }
}

/** Turns a block of coefficients into the samples they stand for, in place. */
void inverseTransform(std::array<s32, 64>& block) {
    std::array<f32, 64> values{};
    for (usize i = 0; i < values.size(); ++i) {
        values[i] = static_cast<f32>(block[i]);
    }
    for (usize row = 0; row < kBlockSize; ++row) {
        inverseTransform8(values, row * kBlockSize, 1);
    }
    for (usize column = 0; column < kBlockSize; ++column) {
        inverseTransform8(values, column, kBlockSize);
    }
    for (usize i = 0; i < values.size(); ++i) {
        block[i] = static_cast<s32>(std::floor(values[i] + 0.5f));
    }
}

/** Copies a square of `reference`, moved by a vector in half pixels, to (x, y) of `out`, or
 * averages it with what is there. A square reaching past the plane repeats its edge. */
void predictPlane(const Mpeg1Plane& reference, Mpeg1Plane& out, u32 x, u32 y, u32 size, s32 right,
                  s32 down, bool average) {
    const s32 fromX = static_cast<s32>(x) + (right >> 1);
    const s32 fromY = static_cast<s32>(y) + (down >> 1);
    const bool halfX = (right & 1) != 0;
    const bool halfY = (down & 1) != 0;
    const auto width = static_cast<s32>(reference.width);
    const auto height = static_cast<s32>(reference.height);
    const auto reach = static_cast<s32>(size);

    const auto run = [&](const auto& sample) {
        for (u32 row = 0; row < size; ++row) {
            const std::span<u8> to =
                std::span(out.pixels).subspan((usize{y} + row) * out.width + x, size);
            const s32 py = fromY + static_cast<s32>(row);
            for (u32 column = 0; column < size; ++column) {
                const s32 px = fromX + static_cast<s32>(column);
                s32 value = sample(px, py);
                if (halfX && halfY) {
                    value = (value + sample(px + 1, py) + sample(px, py + 1) +
                             sample(px + 1, py + 1) + 2) /
                            4;
                } else if (halfX) {
                    value = (value + sample(px + 1, py) + 1) / 2;
                } else if (halfY) {
                    value = (value + sample(px, py + 1) + 1) / 2;
                }
                to[column] = static_cast<u8>(average ? (to[column] + value + 1) / 2 : value);
            }
        }
    };
    const bool inside = fromX >= 0 && fromY >= 0 && fromX + reach + (halfX ? 1 : 0) <= width &&
                        fromY + reach + (halfY ? 1 : 0) <= height;
    if (inside) {
        run([&](s32 px, s32 py) -> s32 {
            return reference
                .pixels[static_cast<usize>(py) * reference.width + static_cast<usize>(px)];
        });
    } else {
        run([&](s32 px, s32 py) -> s32 {
            const auto clampedX = static_cast<usize>(std::clamp(px, 0, width - 1));
            const auto clampedY = static_cast<usize>(std::clamp(py, 0, height - 1));
            return reference.pixels[clampedY * reference.width + clampedX];
        });
    }
}

Mpeg1Plane plane(u32 width, u32 height, u8 fill) {
    return Mpeg1Plane{width, height, std::vector<u8>(usize{width} * height, fill)};
}

} // namespace

bool Mpeg1VideoDecoder::startsStream(std::span<const u8> bytes) {
    return bytes.size() >= kStartCodeSize && bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 1 &&
           bytes[3] == kSequenceCode;
}

Mpeg1VideoDecoder::Mpeg1VideoDecoder(std::vector<u8> stream) : m_stream(std::move(stream)) {
    if (!startsStream(m_stream)) {
        throw FormatError("not an MPEG-1 video stream");
    }
    BitReader in{m_stream, kStartCodeSize};
    readSequenceHeader(in);
    m_position = in.byte();

    for (usize at = 0; at + 3 < m_stream.size(); ++at) {
        if (m_stream[at] == 0 && m_stream[at + 1] == 0 && m_stream[at + 2] == 1 &&
            m_stream[at + 3] == kPictureCode) {
            ++m_pictureCount;
        }
    }

    constexpr u8 kBlackLuma = 16;
    constexpr u8 kNoColour = 128;
    const u32 lumaWidth = m_blocksWide * kMacroblockSize;
    const u32 lumaHeight = m_blocksHigh * kMacroblockSize;
    for (Mpeg1Picture& picture : m_pictures) {
        picture.luma = plane(lumaWidth, lumaHeight, kBlackLuma);
        picture.blue = plane(lumaWidth / 2, lumaHeight / 2, kNoColour);
        picture.red = plane(lumaWidth / 2, lumaHeight / 2, kNoColour);
    }
    m_frame = Image::filled(m_width, m_height, Color::rgba(0, 0, 0));
}

void Mpeg1VideoDecoder::readSequenceHeader(BitReader& in) {
    const u32 width = in.read(12);
    const u32 height = in.read(12);
    in.skip(4); // the pixel's shape
    const u32 rate = in.read(4);
    in.skip(18 + 1 + 10 + 1); // bit rate, marker, buffer size, constrained flag
    std::array<u8, 64> intra = kDefaultIntraMatrix;
    std::array<u8, 64> inter{};
    inter.fill(kDefaultInterWeight);
    for (std::array<u8, 64>* matrix : {&intra, &inter}) {
        if (in.flag()) {
            for (const u8 place : kZigzag) {
                (*matrix)[place] = static_cast<u8>(in.read(8));
            }
        }
    }
    if (in.overrun() || width == 0 || height == 0 || width > kMaxSide || height > kMaxSide ||
        rate == 0 || rate >= kPictureRates.size()) {
        throw FormatError("MPEG-1 sequence header is not usable");
    }
    if (m_width != 0 && (width != m_width || height != m_height)) {
        throw FormatError("MPEG-1 picture size changes within the stream");
    }
    m_width = width;
    m_height = height;
    m_blocksWide = (width + kMacroblockSize - 1) / kMacroblockSize;
    m_blocksHigh = (height + kMacroblockSize - 1) / kMacroblockSize;
    m_framesPerSecond = kPictureRates[rate];
    m_intraMatrix = intra;
    m_interMatrix = inter;
}

bool Mpeg1VideoDecoder::decodeNext() {
    BitReader in{m_stream, m_position};
    for (;;) {
        const auto code = in.nextStartCode();
        // A picture that fails leaves the search past its start code.
        m_position = in.byte();
        if (!code.has_value()) {
            if (m_backwardPending) {
                m_backwardPending = false;
                show(m_backward);
                return true;
            }
            return false;
        }
        if (*code == kSequenceCode) {
            readSequenceHeader(in);
        } else if (*code == kPictureCode && decodePicture(in)) {
            m_position = in.byte();
            return true;
        }
    }
}

bool Mpeg1VideoDecoder::decodePicture(BitReader& in) {
    in.skip(10); // the picture's place among those shown
    const u32 type = in.read(3);
    in.skip(16); // buffer delay
    if (type < 1 || type > 3) {
        throw FormatError("MPEG-1 picture type is not supported");
    }
    m_type = static_cast<PictureType>(type);
    if (m_type != PictureType::Intra) {
        m_forwardMotion.fullPixel = in.flag();
        m_forwardMotion.codeSize = in.read(3);
    }
    if (m_type == PictureType::Bidirectional) {
        m_backwardMotion.fullPixel = in.flag();
        m_backwardMotion.codeSize = in.read(3);
    }
    if (m_type != PictureType::Intra &&
        (m_forwardMotion.codeSize == 0 ||
         (m_type == PictureType::Bidirectional && m_backwardMotion.codeSize == 0))) {
        throw FormatError("MPEG-1 picture has no motion vector size");
    }

    if (m_type == PictureType::Bidirectional) {
        // Without both its references (a stream cut into) the picture is passed over.
        if (m_references < 2) {
            return false;
        }
        m_target = m_between;
        decodeSlices(in);
        show(m_between);
        return true;
    }
    if (m_type == PictureType::Predicted && m_references == 0) {
        return false;
    }
    std::swap(m_forward, m_backward);
    m_target = m_backward;
    decodeSlices(in);
    m_references = std::min<u32>(m_references + 1, 2);
    // A reference is shown when the next one arrives, after the pictures between them.
    const bool earlier = std::exchange(m_backwardPending, true);
    if (earlier) {
        show(m_forward);
    }
    return earlier;
}

void Mpeg1VideoDecoder::decodeSlices(BitReader& in) {
    for (;;) {
        const auto code = in.nextStartCode();
        if (!code.has_value()) {
            return;
        }
        if (*code < kFirstSliceCode || *code > kLastSliceCode) {
            in.seekByte(in.byte() - kStartCodeSize);
            return;
        }
        decodeSlice(in, *code);
    }
}

void Mpeg1VideoDecoder::decodeSlice(BitReader& in, u32 row) {
    if (row > m_blocksHigh) {
        throw FormatError("MPEG-1 slice lies below its picture");
    }
    m_quantizer = in.read(5);
    while (in.flag()) {
        in.skip(8);
    }
    resetDc();
    m_forwardMotion.vector = {};
    m_backwardMotion.vector = {};
    m_forwardMotion.used = false;
    m_backwardMotion.used = false;

    const u32 count = m_blocksWide * m_blocksHigh;
    u32 address = (row - 1) * m_blocksWide;
    bool first = true;
    do {
        u32 increment = 0;
        for (;;) {
            const s32 value = tables().increment.read(in);
            if (value == kIncrementEscape) {
                increment += kIncrementEscapeSize;
            } else if (value != kIncrementStuffing) {
                increment += static_cast<u32>(value);
                break;
            }
        }
        // A slice's first increment places its first macroblock; later ones pass over those
        // the stream leaves out.
        const u32 skipped = increment - 1;
        if (skipped >= count - address) {
            throw FormatError("MPEG-1 macroblock lies outside its picture");
        }
        if (first) {
            address += skipped;
            first = false;
        } else {
            for (u32 i = 0; i < skipped; ++i) {
                skipMacroblock(address++);
            }
        }
        decodeMacroblock(in, address++);
    } while (address < count && in.peek(kEndOfSliceBits) != 0 && !in.overrun());
}

void Mpeg1VideoDecoder::skipMacroblock(u32 address) {
    if (m_type == PictureType::Intra) {
        throw FormatError("MPEG-1 intra picture leaves a macroblock out");
    }
    resetDc();
    if (m_type == PictureType::Predicted) {
        // Left out of a predicted picture, a macroblock stays where it was.
        m_forwardMotion.vector = {};
        m_forwardMotion.used = true;
        m_backwardMotion.used = false;
    }
    // Left out of a bidirectional one, it moves as the macroblock before it did.
    predict(address);
}

void Mpeg1VideoDecoder::decodeMacroblock(BitReader& in, u32 address) {
    const Tables& codes = tables();
    const CodeTable& types = m_type == PictureType::Intra       ? codes.intraType
                             : m_type == PictureType::Predicted ? codes.predictedType
                                                                : codes.bidirectionalType;
    const auto type = static_cast<u32>(types.read(in));
    if ((type & kQuantizer) != 0) {
        m_quantizer = in.read(5);
    }
    const bool intra = (type & kIntra) != 0;
    if (intra) {
        m_forwardMotion.vector = {};
        m_backwardMotion.vector = {};
        m_forwardMotion.used = false;
        m_backwardMotion.used = false;
    } else {
        resetDc();
        const bool forward = (type & kForward) != 0;
        const bool backward = (type & kBackward) != 0;
        if (forward) {
            readMotion(in, m_forwardMotion);
        } else if (m_type == PictureType::Predicted) {
            m_forwardMotion.vector = {};
        }
        if (backward) {
            readMotion(in, m_backwardMotion);
        }
        m_forwardMotion.used = forward || m_type == PictureType::Predicted;
        m_backwardMotion.used = backward;
        predict(address);
    }

    constexpr u32 kEveryBlock = 63;
    constexpr u32 kBlocks = 6;
    constexpr u32 kFirstBlock = 32;
    u32 pattern = intra ? kEveryBlock : 0;
    if ((type & kPattern) != 0) {
        pattern = static_cast<u32>(codes.pattern.read(in));
    }
    for (u32 block = 0; block < kBlocks; ++block) {
        if ((pattern & (kFirstBlock >> block)) != 0) {
            decodeBlock(in, address, block, intra);
        }
    }
}

void Mpeg1VideoDecoder::readMotion(BitReader& in, Motion& motion) {
    const u32 extraBits = motion.codeSize - 1;
    const auto scale = static_cast<s32>(1U << extraBits);
    const s32 range = 16 * scale;
    for (s32* part : {&motion.vector.right, &motion.vector.down}) {
        const s32 code = tables().motion.read(in);
        s32 step = code;
        if (code != 0 && extraBits != 0) {
            const s32 size =
                (std::abs(code) - 1) * scale + static_cast<s32>(in.read(extraBits)) + 1;
            step = code < 0 ? -size : size;
        }
        // A vector past either end of its range comes round to the other.
        s32 value = *part + step;
        if (value < -range) {
            value += 2 * range;
        } else if (value >= range) {
            value -= 2 * range;
        }
        *part = value;
    }
}

void Mpeg1VideoDecoder::predict(u32 address) {
    const bool forward = m_forwardMotion.used || !m_backwardMotion.used;
    if (forward) {
        predictFrom(m_pictures[m_forward], m_forwardMotion, address, false);
    }
    if (m_backwardMotion.used) {
        predictFrom(m_pictures[m_backward], m_backwardMotion, address, forward);
    }
}

void Mpeg1VideoDecoder::predictFrom(const Mpeg1Picture& reference, const Motion& motion,
                                    u32 address, bool average) {
    const s32 scale = motion.fullPixel ? 2 : 1;
    const s32 right = motion.vector.right * scale;
    const s32 down = motion.vector.down * scale;
    const u32 x = (address % m_blocksWide) * kMacroblockSize;
    const u32 y = (address / m_blocksWide) * kMacroblockSize;
    Mpeg1Picture& out = m_pictures[m_target];
    predictPlane(reference.luma, out.luma, x, y, kMacroblockSize, right, down, average);
    // The colour planes move half as far, the odd half pixel dropped toward zero.
    predictPlane(reference.blue, out.blue, x / 2, y / 2, kBlockSize, right / 2, down / 2, average);
    predictPlane(reference.red, out.red, x / 2, y / 2, kBlockSize, right / 2, down / 2, average);
}

void Mpeg1VideoDecoder::decodeBlock(BitReader& in, u32 address, u32 block, bool intra) {
    constexpr u32 kLumaBlocks = 4;
    constexpr s32 kMinCoefficient = -2048;
    constexpr s32 kMaxCoefficient = 2047;
    const Tables& codes = tables();

    std::array<s32, 64> values{};
    u32 next = 0; // the place in sending order the next coefficient's run starts from
    bool flat = true;
    if (intra) {
        s32& past = block < kLumaBlocks ? m_dcLuma : (block == kLumaBlocks ? m_dcBlue : m_dcRed);
        const auto size = static_cast<u32>(
            (block < kLumaBlocks ? codes.lumaDcSize : codes.chromaDcSize).read(in));
        if (size != 0) {
            // A difference whose first bit is clear is a negative one.
            const u32 bits = in.read(size);
            const u32 top = 1U << (size - 1);
            const auto difference = static_cast<s32>(bits);
            past +=
                ((bits & top) != 0 ? difference : difference - static_cast<s32>(2 * top) + 1) * 8;
        }
        values[0] = past;
        next = 1;
    }

    const std::array<u8, 64>& matrix = intra ? m_intraMatrix : m_interMatrix;
    const auto quantizer = static_cast<s32>(m_quantizer);
    for (bool first = !intra;; first = false) {
        s32 run = 0;
        s32 level = 0;
        if (first && in.peek(1) != 0) {
            // A block's first coefficient has a shorter code for a level of one.
            in.skip(1);
            level = in.flag() ? -1 : 1;
        } else {
            const s32 code = codes.coefficient.read(in);
            if (code == kEndOfBlock) {
                break;
            }
            if (code == kCoefficientEscape) {
                run = static_cast<s32>(in.read(6));
                level = static_cast<s32>(in.read(8));
                if (level == 0) {
                    level = static_cast<s32>(in.read(8));
                } else if (level == 128) {
                    level = static_cast<s32>(in.read(8)) - 256;
                } else if (level > 128) {
                    level -= 256;
                }
            } else {
                run = static_cast<s32>(static_cast<u32>(code) >> kRunShift);
                level = static_cast<s32>(static_cast<u32>(code) & kLevelMask);
                if (in.flag()) {
                    level = -level;
                }
            }
        }
        next += static_cast<u32>(run);
        if (next >= values.size()) {
            throw FormatError("MPEG-1 block runs past its last coefficient");
        }
        const u8 place = kZigzag[next++];
        s32 value = intra ? level * quantizer * matrix[place] / 8
                          : (2 * level + signOf(level)) * quantizer * matrix[place] / 16;
        // The format keeps every coefficient odd, stepping an even one toward zero.
        if (value % 2 == 0) {
            value -= signOf(value);
        }
        values[place] = std::clamp(value, kMinCoefficient, kMaxCoefficient);
        flat = flat && place == 0;
    }

    if (flat) {
        // Alone, the first coefficient is an eighth of every sample.
        values.fill(static_cast<s32>(std::floor(static_cast<f32>(values[0]) / 8.0f + 0.5f)));
    } else {
        inverseTransform(values);
    }

    Mpeg1Picture& picture = m_pictures[m_target];
    const bool luma = block < kLumaBlocks;
    Mpeg1Plane& out = luma ? picture.luma : (block == kLumaBlocks ? picture.blue : picture.red);
    const u32 size = luma ? kMacroblockSize : kBlockSize;
    const u32 x = (address % m_blocksWide) * size + (luma ? (block & 1U) * kBlockSize : 0);
    const u32 y = (address / m_blocksWide) * size + (luma ? (block >> 1U) * kBlockSize : 0);
    for (u32 row = 0; row < kBlockSize; ++row) {
        const std::span<u8> to =
            std::span(out.pixels).subspan((usize{y} + row) * out.width + x, kBlockSize);
        for (u32 column = 0; column < kBlockSize; ++column) {
            const s32 sample = values[usize{row} * kBlockSize + column];
            to[column] = clampToByte(intra ? sample : to[column] + sample);
        }
    }
}

void Mpeg1VideoDecoder::resetDc() {
    m_dcLuma = kDcReset;
    m_dcBlue = kDcReset;
    m_dcRed = kDcReset;
}

void Mpeg1VideoDecoder::show(usize picture) {
    // ITU-R BT.601 studio levels, in 1/256ths.
    constexpr s32 kLumaFloor = 16;
    constexpr s32 kChromaZero = 128;
    constexpr s32 kLumaGain = 298;
    constexpr s32 kRedFromRed = 409;
    constexpr s32 kGreenFromBlue = 100;
    constexpr s32 kGreenFromRed = 208;
    constexpr s32 kBlueFromBlue = 516;
    constexpr s32 kRound = 128;

    m_shown = picture;
    const Mpeg1Picture& from = m_pictures[picture];
    for (u32 y = 0; y < m_height; ++y) {
        const usize lumaRow = usize{y} * from.luma.width;
        const usize chromaRow = usize{y / 2} * from.blue.width;
        const std::span<u8> to = m_frame.row(y);
        for (u32 x = 0; x < m_width; ++x) {
            const s32 light = kLumaGain * (from.luma.pixels[lumaRow + x] - kLumaFloor) + kRound;
            const s32 b = from.blue.pixels[chromaRow + x / 2] - kChromaZero;
            const s32 r = from.red.pixels[chromaRow + x / 2] - kChromaZero;
            const usize at = usize{x} * 4;
            to[at] = clampToByte((light + kRedFromRed * r) / 256);
            to[at + 1] = clampToByte((light - kGreenFromBlue * b - kGreenFromRed * r) / 256);
            to[at + 2] = clampToByte((light + kBlueFromBlue * b) / 256);
            to[at + 3] = 255;
        }
    }
}

} // namespace gdl
