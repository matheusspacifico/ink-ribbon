// Native version of the MusyX mixer, the game's audio microcode, for hosts
// where the recompiled one is too slow (the Old 3DS has no vector unit). It
// writes exactly the bytes the microcode writes to RDRAM, which RE2_RSP_CHECK
// verifies on the PC (rsp_check.cpp). Written from the microcode; what the
// task does and the layout of its data: docs/ROM_NOTES.md, "Audio".
//
// A task is checked as a whole before anything is written. If it holds a case
// that is not reproduced here, musyx() returns false and the caller runs the
// microcode.
//
// `mem` stands for DMEM and keeps the microcode's layout, because its samples
// are read with a 4-point filter that can reach a little past what was loaded
// for a voice. It differs in byte order: halfword i of `mem` is the
// halfword at DMEM address 2 * i, in the host's order. RDRAM holds big-endian
// words as host words, so a word of one is a word of the other rotated by 16.
//
// For the ARM11: 32-bit arithmetic only in the loops, no heap. The products
// use ARMv6's 16-bit multiplies through the wrappers below, which are plain
// C++ elsewhere.
#include <cstdint>
#include <cstring>

#if defined(__ARM_FEATURE_SIMD32) && defined(__ARM_FEATURE_DSP)
#include <arm_acle.h>
#define MUSYX_ARM 1
#else
#define MUSYX_ARM 0
#endif

#include "librecomp/rsp.hpp"

#include "rsp_native.hpp"

namespace {

using Word = uint32_t __attribute__((may_alias));
// Two words loaded at once from a multiple of 8.
using TwoWords = uint64_t __attribute__((may_alias));

// ---------------------------------------------------------------------------
// 16-bit arithmetic. B is the low half of a word, T the high half. All sums
// wrap at 32 bits, like the vector unit's accumulator above bit 16.

inline int32_t low(uint32_t v) { return (int16_t)v; }
inline int32_t high(uint32_t v) { return (int32_t)v >> 16; }
// Low half of a, high half of b.
inline uint32_t halves(uint32_t a, uint32_t b) { return (a & 0xFFFF) | (b & 0xFFFF0000); }

#if MUSYX_ARM
inline uint32_t mla_bb(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)__smlabb((int)a, (int)b, (int)c); }
inline uint32_t mla_bt(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)__smlabt((int)a, (int)b, (int)c); }
inline uint32_t mla_tb(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)__smlatb((int)a, (int)b, (int)c); }
inline uint32_t mla_tt(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)__smlatt((int)a, (int)b, (int)c); }
inline uint32_t mla_dual(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)__smlad((int16x2_t)a, (int16x2_t)b, (int)c); }
inline uint32_t mla_cross(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)__smladx((int16x2_t)a, (int16x2_t)b, (int)c); }
inline int32_t clamp16(int32_t v) { return __ssat(v, 16); }
inline uint32_t add_halves(uint32_t a, uint32_t b) { return (uint32_t)__qadd16((int16x2_t)a, (int16x2_t)b); }
// Bytes 1 and 3, sign-extended.
inline uint32_t top_bytes(uint32_t v) { return (uint32_t)__sxtb16((int8x4_t)(v >> 8 | v << 24)); }
// Two rounded products as the halves of a word: a >> 15, b >> 15.
inline uint32_t join_products(uint32_t a, uint32_t b) {
    uint32_t v;
    asm("pkhtb %0, %1, %2, asr #15" : "=r"(v) : "r"(b << 1), "r"(a));
    return v;
}
#else
inline int32_t clamp16(int32_t v) { return v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v; }
inline uint32_t mla_bb(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)(low(a) * low(b)) + c; }
inline uint32_t mla_bt(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)(low(a) * high(b)) + c; }
inline uint32_t mla_tb(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)(high(a) * low(b)) + c; }
inline uint32_t mla_tt(uint32_t a, uint32_t b, uint32_t c) { return (uint32_t)(high(a) * high(b)) + c; }
inline uint32_t mla_dual(uint32_t a, uint32_t b, uint32_t c) { return mla_bb(a, b, mla_tt(a, b, c)); }
inline uint32_t mla_cross(uint32_t a, uint32_t b, uint32_t c) { return mla_bt(a, b, mla_tb(a, b, c)); }
inline uint32_t add_halves(uint32_t a, uint32_t b) {
    return (uint32_t)(clamp16(low(a) + low(b)) & 0xFFFF) | (uint32_t)clamp16(high(a) + high(b)) << 16;
}
inline uint32_t top_bytes(uint32_t v) {
    return (uint32_t)((int8_t)(v >> 8) & 0xFFFF) | (uint32_t)(int8_t)(v >> 24) << 16;
}
inline uint32_t join_products(uint32_t a, uint32_t b) {
    return ((uint32_t)((int32_t)a >> 15) & 0xFFFF) | ((b << 1) & 0xFFFF0000);
}
#endif

// The vector unit's VMULF: a product of two signed fractions, rounded.
inline int32_t mul_round(int32_t a, int32_t b) { return clamp16((a * b + 0x4000) >> 15); }

// ---------------------------------------------------------------------------
// DMEM

alignas(8) int16_t mem[0x800];

// The microcode's addresses.
constexpr uint32_t FILTER = 0x28;        // 64 phases of 4 coefficients
constexpr uint32_t LAST = 0xB40;         // last products of up to 16 voices
constexpr uint32_t STATE = 0xBC0;        // kept in RDRAM between tasks
constexpr uint32_t STATE_SIZE = 0x198;
constexpr uint32_t SURROUND = 0xBD0;
constexpr uint32_t ECHO_HISTORY = 0xD50;
constexpr uint32_t AUX = 0xD60;
constexpr uint32_t BOOKS = 0xEE0;        // 8 predictors of 2 x 8 coefficients
constexpr uint32_t TEMPORARY = 0x600;    // loop samples, echo, output
constexpr uint32_t INPUT = 0xA00;        // compressed data; samples end here

constexpr uint32_t BLOCK_SAMPLES = 192;
constexpr uint32_t BLOCK_BYTES = BLOCK_SAMPLES * 2;
constexpr uint32_t BLOCK_SIZE = 0xA10;   // of a block's description
constexpr uint32_t VOICE_SIZE = 0x50;
constexpr uint32_t MAX_VOICES = 32;
constexpr uint32_t MEMORY_SIZE = 0x800000;

inline int16_t* at(uint32_t dmem_addr) { return mem + dmem_addr / 2; }
inline Word* words_at(uint32_t dmem_addr) { return reinterpret_cast<Word*>(mem + dmem_addr / 2); }

inline uint32_t rotate16(uint32_t v) { return v >> 16 | v << 16; }

// Both work on whole multiples of 8 bytes at multiples of 8, like the SP's
// DMA.
void copy_words(Word* to, const Word* from, uint32_t size) {
    for (const Word* end = from + (((size - 1) | 7) + 1) / 4; from != end; from += 2, to += 2) {
        uint32_t a = from[0], b = from[1];
        to[0] = rotate16(a);
        to[1] = rotate16(b);
    }
}

// For musyx_hashes: FNV-1a over words. Null unless hashes are wanted.
uint32_t *input_hash = nullptr, *output_hash = nullptr;
constexpr uint32_t HASH_START = 2166136261U;

void add_to_hash(uint32_t* hash, uint32_t value) { *hash = (*hash ^ value) * 16777619U; }
void add_to_hash(uint32_t* hash, const Word* words, uint32_t size) {
    for (uint32_t i = 0; i < (((size - 1) | 7) + 1) / 4; i++) {
        add_to_hash(hash, words[i]);
    }
}

void load(const uint8_t* rdram, uint32_t dmem_addr, uint32_t addr, uint32_t size) {
    copy_words(words_at(dmem_addr & 0xFF8), reinterpret_cast<const Word*>(rdram + (addr & 0xFFFFF8)), size);
}
void store(uint8_t* rdram, uint32_t addr, uint32_t dmem_addr, uint32_t size) {
    const Word* from = words_at(dmem_addr & 0xFF8);
    copy_words(reinterpret_cast<Word*>(rdram + (addr & 0xFFFFF8)), from, size);
    if (output_hash != nullptr) {
        add_to_hash(output_hash, from, size);
    }
}

// ---------------------------------------------------------------------------
// Descriptions in RDRAM

struct Description {
    const uint8_t* p;
    Description(const uint8_t* rdram, uint32_t addr) : p(rdram + (addr & 0xFFFFF8)) {}
    uint32_t word(uint32_t offset) const { return *reinterpret_cast<const Word*>(p + offset); }
    uint32_t half(uint32_t offset) const {
        return (word(offset & ~3U) >> ((offset & 2) != 0 ? 0 : 16)) & 0xFFFF;
    }
    uint32_t byte(uint32_t offset) const { return p[offset ^ 3]; }
};

// Offsets in a block's description.
enum : uint32_t { BLOCK_ECHO_INDEX = 2, BLOCK_LAST_MASK = 4, BLOCK_STATE = 8, BLOCK_ECHO = 0xC, BLOCK_VOICES = 0x10 };
// Offsets in a voice's. A segment is two addresses and two sizes: the second
// part follows the first in DMEM.
enum : uint32_t {
    VOICE_VOLUME = 0,        // left, right, surround, aux; 16.16
    VOICE_VOLUME_STEP = 0x10,
    VOICE_FRACTION = 0x20,
    VOICE_PITCH = 0x22,      // 4.12
    VOICE_DATA = 0x24,       // segment
    VOICE_LOOP_DATA = 0x30,  // segment
    VOICE_FRAMES = 0x3C,     // ADPCM frames, 0 for plain samples
    VOICE_LOOP_FRAMES = 0x3D,
    VOICE_SKIP = 0x3E,       // samples to skip; for ADPCM bits 0-4, and the
                             // rest: start at the second frame of a pair
    VOICE_LOOP_SKIP = 0x3F,
    VOICE_BOOKS = 0x40,      // address of the predictors
    VOICE_SAMPLES = 0x40,    // plain samples: number, and whether there is a loop segment
    VOICE_HAS_LOOP = 0x42,
    VOICE_OUTPUT = 0x44,     // in the last voice only: where the block goes
    VOICE_END = 0x48,        // positions, in samples
    VOICE_RESTART = 0x4A,    // bit 15: in the loop segment
    VOICE_START = 0x4E,
};
constexpr uint32_t SEGMENT_SIZE = 8, SEGMENT_SIZE_2 = 10;
enum : uint32_t {
    ECHO_BUFFER = 0, ECHO_LENGTH = 4, ECHO_TAPS = 8, ECHO_GAIN = 0xA, ECHO_DELAYS = 0xC, ECHO_TAP_GAINS = 0x2C,
    ECHO_FILTER = 0x40, ECHO_SIZE = 0x48,
};

// Where a voice reads its samples: `mem` indices, 16.16 where not whole.
struct Positions {
    uint32_t base;           // the first decoded sample
    uint32_t start, step;
    uint32_t end, restart;   // whole; at `end` it continues at `restart`
};

Positions positions(const Description& voice) {
    uint32_t skip = voice.byte(VOICE_SKIP), frames = voice.byte(VOICE_FRAMES), samples;
    if (frames != 0) {
        samples = frames * 32;
        skip &= 0x1F;
    }
    else {
        samples = (voice.half(VOICE_SAMPLES) + skip + 3) & ~3U;
    }
    Positions p;
    p.base = INPUT / 2 - samples;
    p.start = (p.base + skip + voice.half(VOICE_START)) << 16 | voice.half(VOICE_FRACTION);
    p.step = voice.half(VOICE_PITCH) << 4;
    p.end = p.base + voice.half(VOICE_END);
    uint32_t restart = voice.half(VOICE_RESTART);
    p.restart = (restart & 0x7FFF) + ((restart & 0x8000) != 0 ? TEMPORARY / 2 : p.base);
    return p;
}

// ---------------------------------------------------------------------------
// Checks

bool in_memory(uint32_t addr, uint32_t size) { return (addr & 0xFFFFFF) + size <= MEMORY_SIZE; }

bool overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size) {
    a &= 0xFFFFF8;
    b &= 0xFFFFF8;
    return a < b + b_size && b < a + a_size;
}

bool check_segment(const Description& voice, uint32_t offset, uint32_t to) {
    uint32_t size = voice.half(offset + SEGMENT_SIZE), size_2 = voice.half(offset + SEGMENT_SIZE_2);
    return size != 0 && to + size + size_2 <= LAST && in_memory(voice.word(offset), size + 8) &&
           (size_2 == 0 || in_memory(voice.word(offset + 4), size_2 + 8));
}

bool check_voice(const Description& voice) {
    uint32_t frames = voice.byte(VOICE_FRAMES);
    bool loop = frames != 0 ? voice.byte(VOICE_LOOP_FRAMES) != 0 : voice.half(VOICE_HAS_LOOP) != 0;
    if (frames != 0) {
        if (frames > 16 || voice.byte(VOICE_LOOP_FRAMES) > 16 || !in_memory(voice.word(VOICE_BOOKS), 0x108)) {
            return false;
        }
    }
    else if (voice.half(VOICE_SAMPLES) + voice.byte(VOICE_SKIP) > 0x1FC) {
        return false;
    }
    Positions p = positions(voice);
    if (!check_segment(voice, VOICE_DATA, frames != 0 ? INPUT : p.base * 2) ||
        (loop && !check_segment(voice, VOICE_LOOP_DATA, frames != 0 ? INPUT : TEMPORARY))) {
        return false;
    }

    // The microcode keeps 8 positions, advances each by 8 steps at a time and
    // then compares it with the end once. That is the same as going sample by
    // sample if 8 steps are not more than the length of the loop.
    constexpr uint32_t LIMIT = LAST / 2 - 3; // the filter reads 4 samples
    if ((p.start >> 16) >= LIMIT || p.end >= 0x7000) {
        return false;
    }
    uint32_t last = p.start + p.step * (BLOCK_SAMPLES - 1);
    if (last < p.end << 16) {
        if ((last >> 16) >= LIMIT) {
            return false;
        }
    }
    else if ((p.start >> 16) >= p.end || p.end > LIMIT || p.restart >= p.end || p.restart < TEMPORARY / 2 ||
             (p.end - p.restart) << 16 < p.step * 8) {
        return false;
    }

    // No volume may leave 32 bits, where the microcode saturates the upper
    // half only, or reach -1, whose square has no 16-bit result.
    for (uint32_t bus = 0; bus < 4; bus++) {
        int32_t volume = (int32_t)voice.word(VOICE_VOLUME + bus * 4);
        int32_t step = (int32_t)voice.word(VOICE_VOLUME_STEP + bus * 4), change, end;
        if (__builtin_mul_overflow(step, (int32_t)BLOCK_SAMPLES - 1, &change) ||
            __builtin_add_overflow(volume, change, &end) || (volume >> 16) == -0x8000 || (end >> 16) == -0x8000) {
            return false;
        }
    }
    return true;
}

bool check_echo(const uint8_t* rdram, const Description& block, uint32_t data, uint32_t data_size) {
    uint32_t addr = block.word(BLOCK_ECHO);
    if (addr == 0) {
        return true;
    }
    if (!in_memory(addr, ECHO_SIZE)) {
        return false;
    }
    Description echo(rdram, addr);
    uint32_t length = echo.word(ECHO_LENGTH), taps = echo.half(ECHO_TAPS);
    uint32_t position = block.half(BLOCK_ECHO_INDEX) * BLOCK_SAMPLES;
    if (taps == 0 || taps > 8 || length > 0x100000 || position + BLOCK_SAMPLES > length ||
        !in_memory(echo.word(ECHO_BUFFER), length * 2 + 8) ||
        overlap(echo.word(ECHO_BUFFER), length * 2 + 8, data, data_size) ||
        overlap(echo.word(ECHO_BUFFER), length * 2 + 8, addr, ECHO_SIZE)) {
        return false;
    }
    for (uint32_t i = 0; i < taps; i++) {
        if (echo.word(ECHO_DELAYS + i * 4) > length) {
            return false;
        }
    }
    return true;
}

bool check_task(const uint8_t* rdram, uint32_t data, uint32_t blocks) {
    // The nibble multipliers, the ramp and the nibble masks.
    static const uint32_t CONSTANTS[10] = { 0x00010010, 0x01001000, 0x00010010, 0x01001000, 0x00000001,
                                            0x00020003, 0x00040005, 0x00060007, 0xF0000F00, 0x00F0000F };
    for (uint32_t i = 0; i < 10; i++) {
        if (RSP_MEM_W_LOAD(i * 4, 0) != CONSTANTS[i]) {
            return false;
        }
    }
    // Sums of two products of the filter must not saturate.
    for (uint32_t i = 0; i < 128; i++) {
        uint32_t pair = RSP_MEM_W_LOAD(FILTER + i * 4, 0);
        int32_t a = high(pair), b = low(pair);
        if ((a < 0 ? -a : a) + (b < 0 ? -b : b) > 0x7FF0) {
            return false;
        }
    }

    uint32_t data_size = blocks * BLOCK_SIZE;
    if (blocks == 0 || blocks > rsp_native::MusyxHashes::MAX_BLOCKS || !in_memory(data, data_size + 8)) {
        return false;
    }
    for (uint32_t i = 0; i < blocks; i++) {
        Description block(rdram, data + i * BLOCK_SIZE);
        uint32_t state = block.word(BLOCK_STATE);
        if (!in_memory(state, 0x100 + STATE_SIZE + 8) || overlap(state, 0x100 + STATE_SIZE, data, data_size) ||
            !check_echo(rdram, block, data, data_size)) {
            return false;
        }
        uint32_t addr = data + i * BLOCK_SIZE + BLOCK_VOICES, count = 0;
        Description voice(rdram, addr);
        if (voice.half(VOICE_DATA + SEGMENT_SIZE) != 0) {
            for (;;) {
                if (++count > MAX_VOICES || !check_voice(voice)) {
                    return false;
                }
                if (voice.word(VOICE_OUTPUT) != 0) {
                    break;
                }
                addr += VOICE_SIZE;
                voice = Description(rdram, addr);
            }
        }
        uint32_t output = voice.word(VOICE_OUTPUT);
        if (!in_memory(output, BLOCK_BYTES * 2 + 8) || overlap(output, BLOCK_BYTES * 2, data, data_size)) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// ADPCM

// The predictor works on 8 samples at a time: each is the sum of the last two
// samples before the group and of the group's earlier residuals, times
// coefficients, plus its own residual. Residuals come as pairs of 16-bit
// numbers, 16 times the 4-bit value; Shift turns the sum into the
// microcode's scale of 2048 per unit. Returns the last two samples.
template <int Count, bool ShiftRight>
inline uint32_t predict(const Word* book, uint32_t before, const uint32_t* pairs, uint32_t shift, Word* out) {
    constexpr uint32_t UNIT = 2048;
    auto sample = [&](uint32_t history, uint32_t residuals) {
        uint32_t scaled = ShiftRight ? (uint32_t)((int32_t)residuals >> shift) : residuals << shift;
        return (uint32_t)clamp16((int32_t)(history + scaled) >> 11);
    };
    auto join = [](uint32_t first, uint32_t second) { return (first & 0xFFFF) | second << 16; };
    uint32_t p0 = pairs[0], p1 = pairs[1], p2 = pairs[2];
    uint32_t b0 = book[4], b1 = book[5], b2 = book[6];
    // Second and third residual, third first; and so on.
    uint32_t q0 = halves(p1, p0), q1 = halves(p2, p1);

    uint32_t a = book[0], s0, s1;
    s0 = sample(mla_bt(b0, before, mla_bb(a, before, 0)), mla_bb(p0, UNIT, 0));
    s1 = sample(mla_tt(b0, before, mla_tb(a, before, 0)), mla_tb(p0, UNIT, mla_bb(p0, b0, 0)));
    out[0] = join(s0, s1);
    a = book[1];
    s0 = sample(mla_bt(b1, before, mla_bb(a, before, 0)), mla_bb(p1, UNIT, mla_cross(p0, b0, 0)));
    s1 = sample(mla_tt(b1, before, mla_tb(a, before, 0)), mla_tb(p1, UNIT, mla_dual(q0, b0, mla_bb(p0, b1, 0))));
    out[1] = join(s0, s1);
    a = book[2];
    s0 = sample(mla_bt(b2, before, mla_bb(a, before, 0)),
                mla_bb(p2, UNIT, mla_cross(p1, b0, mla_cross(p0, b1, 0))));
    s1 = sample(mla_tt(b2, before, mla_tb(a, before, 0)),
                mla_tb(p2, UNIT, mla_dual(q1, b0, mla_dual(q0, b1, mla_bb(p0, b2, 0)))));
    uint32_t last = join(s0, s1);
    out[2] = last;
    if (Count == 8) {
        uint32_t p3 = pairs[3], b3 = book[7], q2 = halves(p3, p2);
        a = book[3];
        s0 = sample(mla_bt(b3, before, mla_bb(a, before, 0)),
                    mla_bb(p3, UNIT, mla_cross(p2, b0, mla_cross(p1, b1, mla_cross(p0, b2, 0)))));
        s1 = sample(mla_tt(b3, before, mla_tb(a, before, 0)),
                    mla_tb(p3, UNIT,
                           mla_dual(q2, b0, mla_dual(q1, b1, mla_dual(q0, b2, mla_bb(p0, b3, 0))))));
        last = join(s0, s1);
        out[3] = last;
    }
    return last;
}

// Four residuals from a halfword, first in the top bits, as two pairs.
inline void unpack(uint32_t nibbles, uint32_t* pairs) {
    constexpr uint32_t TOP = 0xF000F000;
    pairs[0] = top_bytes(((nibbles & 0xFFFF) | nibbles << 20) & TOP);
    pairs[1] = top_bytes((((nibbles << 8) & 0xFFFF) | nibbles << 28) & TOP);
}

template <bool ShiftRight>
void decode_frame(uint32_t first_two, const int16_t* data, const Word* book, uint32_t shift, Word* out) {
    uint32_t pairs[4];
    unpack((uint16_t)data[0], pairs);
    unpack((uint16_t)data[1], pairs + 2);
    // The frame starts with two whole samples. The place of their residuals
    // is taken by the frame's header.
    out[0] = first_two;
    uint32_t before = predict<6, ShiftRight>(book, first_two, pairs + 1, shift, out + 1);
    for (uint32_t i = 1; i < 4; i++) {
        unpack((uint16_t)data[i * 2], pairs);
        unpack((uint16_t)data[i * 2 + 1], pairs + 2);
        before = predict<8, ShiftRight>(book, before, pairs, shift, out + i * 4);
    }
}

// For scales above 12, which drop bits of the residuals.
void decode_small_frame(uint32_t first_two, const int16_t* data, const int16_t* book, uint32_t scale, int16_t* out) {
    out[0] = (int16_t)first_two;
    out[1] = (int16_t)(first_two >> 16);
    int32_t residuals[32];
    for (uint32_t i = 0; i < 32; i++) {
        residuals[i] = (int16_t)(data[i / 4] << (i % 4 * 4) & 0xF000) >> scale;
    }
    for (uint32_t first = 2; first < 32; first = (first | 7) + 1) {
        int32_t before_2 = out[first - 2], before_1 = out[first - 1];
        for (uint32_t i = first; i < (first | 7) + 1; i++) {
            uint32_t sum = (uint32_t)(book[i - first] * before_2) + (uint32_t)(book[8 + i - first] * before_1) +
                           (uint32_t)(residuals[i] * 2048);
            for (uint32_t j = first; j < i; j++) {
                sum += (uint32_t)(book[8 + i - 1 - j] * residuals[j]);
            }
            out[i] = (int16_t)clamp16((int32_t)sum >> 11);
        }
    }
}

// Frames of 32 samples come in pairs of 40 bytes: the first two samples of
// each, then 16 bytes for each, of which the first is the header.
void decode(uint32_t frames, bool second, uint32_t to) {
    const int16_t* in = at(INPUT);
    Word* out = words_at(to);
    for (; frames != 0; frames--, out += 16) {
        const int16_t* data = in + (second ? 12 : 4);
        uint32_t first_two = *reinterpret_cast<const Word*>(in + (second ? 2 : 0));
        uint32_t header = (uint16_t)data[0] >> 8, scale = header & 0xF;
        // Only 8 predictors are loaded. Beyond them the microcode reads
        // whatever is in DMEM.
        const Word* book = words_at((BOOKS + (header >> 4) * 32) & 0xFFF);
        if (scale <= 8) {
            decode_frame<false>(first_two, data, book, 8 - scale, out);
        }
        else if (scale <= 12) {
            decode_frame<true>(first_two, data, book, scale - 8, out);
        }
        else {
            decode_small_frame(first_two, data, reinterpret_cast<const int16_t*>(book), scale,
                               reinterpret_cast<int16_t*>(out));
        }
        in += second ? 20 : 0;
        second = !second;
    }
}

// ---------------------------------------------------------------------------
// Mixing

// Left in the low half, right in the high one.
alignas(8) uint32_t mix[BLOCK_SAMPLES];
// The current voice at the output's rate.
alignas(4) int16_t resampled[BLOCK_SAMPLES];

// One sample at `position`, with a 4-point filter.
inline int32_t interpolate(const uint8_t* filter, uint32_t position) {
    uint64_t c = *reinterpret_cast<const TwoWords*>(filter + ((position >> 7) & 0x1F8));
    uint32_t c01 = (uint32_t)c, c23 = (uint32_t)(c >> 32);
    const int16_t* s = mem + (position >> 16);
    int32_t sum = (int32_t)mla_bb((uint32_t)s[0], c01, 0x4000) >> 15;
    sum += (int32_t)mla_bt((uint32_t)s[1], c01, 0x4000) >> 15;
    sum += (int32_t)mla_bb((uint32_t)s[2], c23, 0x4000) >> 15;
    sum += (int32_t)mla_bt((uint32_t)s[3], c23, 0x4000) >> 15;
    return clamp16(sum);
}

int16_t* resample(uint32_t position, uint32_t step, uint32_t count, int16_t* out) {
    const uint8_t* filter = reinterpret_cast<const uint8_t*>(at(FILTER));
    for (int16_t* end = out + (count & ~3U); out != end; out += 4) {
        out[0] = (int16_t)interpolate(filter, position);
        position += step;
        out[1] = (int16_t)interpolate(filter, position);
        position += step;
        out[2] = (int16_t)interpolate(filter, position);
        position += step;
        out[3] = (int16_t)interpolate(filter, position);
        position += step;
    }
    for (int16_t* end = out + (count & 3); out != end; position += step) {
        *out++ = (int16_t)interpolate(filter, position);
    }
    return out;
}

void resample_voice(const Positions& p) {
    uint32_t position = p.start, left = BLOCK_SAMPLES, end = p.end << 16;
    int16_t* out = resampled;
    // The last position compared with the end is the last one read.
    while (position + p.step * (left - 1) >= end) {
        uint32_t count = (end - position + p.step - 1) / p.step;
        out = resample(position, p.step, count, out);
        left -= count;
        position += p.step * count - ((p.end - p.restart) << 16);
    }
    resample(position, p.step, left, out);
}

struct Volume {
    int32_t value, step;
    Volume(const Description& voice, uint32_t bus) :
        value((int32_t)voice.word(VOICE_VOLUME + bus * 4)), step((int32_t)voice.word(VOICE_VOLUME_STEP + bus * 4)) {}
    // A volume moves in one direction, so this covers the whole block.
    bool silent() const { return ((value | (value + step * ((int32_t)BLOCK_SAMPLES - 1))) & 0xFFFF0000) == 0; }
};

// Products with the upper half of a volume, before the shift by 15.
inline uint32_t product_low(uint32_t samples, int32_t volume) { return mla_bt(samples, (uint32_t)volume, 0x4000); }
inline uint32_t product_high(uint32_t samples, int32_t volume) { return mla_tt(samples, (uint32_t)volume, 0x4000); }

// These return the last sample's products, not mixed.
template <bool Equal, bool Moving>
uint32_t mix_left_right(Volume left, Volume right) {
    const Word* in = reinterpret_cast<const Word*>(resampled);
    uint32_t both;
    for (uint32_t *out = mix, *end = mix + BLOCK_SAMPLES; out != end; out += 2) {
        uint32_t samples = *in++;
        uint32_t l = product_low(samples, left.value), r = Equal ? l : product_low(samples, right.value);
        uint32_t first = join_products(l, r);
        left.value += Moving ? left.step : 0;
        right.value += Moving ? right.step : 0;
        l = product_high(samples, left.value);
        r = Equal ? l : product_high(samples, right.value);
        both = join_products(l, r);
        left.value += Moving ? left.step : 0;
        right.value += Moving ? right.step : 0;
        uint32_t a = out[0], b = out[1];
        out[0] = add_halves(a, first);
        out[1] = add_halves(b, both);
    }
    return both;
}

uint32_t mix_left_right(Volume left, Volume right) {
    bool moving = (left.step | right.step) != 0;
    if (left.value == right.value && left.step == right.step) {
        return moving ? mix_left_right<true, true>(left, right) : mix_left_right<true, false>(left, right);
    }
    return moving ? mix_left_right<false, true>(left, right) : mix_left_right<false, false>(left, right);
}

int32_t mix_mono(Volume volume, uint32_t to) {
    const Word* in = reinterpret_cast<const Word*>(resampled);
    uint32_t both;
    for (Word *out = words_at(to), *end = out + BLOCK_SAMPLES / 2; out != end; out++) {
        uint32_t samples = *in++;
        uint32_t first = product_low(samples, volume.value);
        volume.value += volume.step;
        both = join_products(first, product_high(samples, volume.value));
        volume.value += volume.step;
        *out = add_halves(*out, both);
    }
    return high(both);
}

void mix_voice(const Description& voice, int16_t* last) {
    enum { LEFT, RIGHT, SURROUND_BUS, AUX_BUS };
    Volume left(voice, LEFT), right(voice, RIGHT), surround(voice, SURROUND_BUS), aux(voice, AUX_BUS);
    bool main_silent = left.silent() && right.silent();
    last[0] = last[1] = last[2] = last[3] = 0;
    if (main_silent && surround.silent() && aux.silent()) {
        return;
    }
    resample_voice(positions(voice));
    if (!main_silent) {
        uint32_t both = mix_left_right(left, right);
        last[0] = (int16_t)both;
        last[1] = (int16_t)(both >> 16);
    }
    if (!surround.silent()) {
        last[2] = (int16_t)mix_mono(surround, SURROUND);
    }
    if (!aux.silent()) {
        last[3] = (int16_t)mix_mono(aux, AUX);
    }
}

// ---------------------------------------------------------------------------
// The rest of a block

void load_segment(const uint8_t* rdram, const Description& voice, uint32_t offset, uint32_t to) {
    uint32_t size = voice.half(offset + SEGMENT_SIZE), size_2 = voice.half(offset + SEGMENT_SIZE_2);
    load(rdram, to, voice.word(offset), size);
    if (size_2 != 0) {
        load(rdram, to + size, voice.word(offset + 4), size_2);
    }
}

void load_samples(const uint8_t* rdram, const Description& voice) {
    uint32_t base = positions(voice).base * 2, frames = voice.byte(VOICE_FRAMES);
    if (frames == 0) {
        load_segment(rdram, voice, VOICE_DATA, base);
        if (voice.half(VOICE_HAS_LOOP) != 0) {
            load_segment(rdram, voice, VOICE_LOOP_DATA, TEMPORARY);
        }
        return;
    }
    load(rdram, BOOKS, voice.word(VOICE_BOOKS), 0x100);
    load_segment(rdram, voice, VOICE_DATA, INPUT);
    decode(frames, voice.byte(VOICE_SKIP) >= 0x20, base);
    if (uint32_t loop_frames = voice.byte(VOICE_LOOP_FRAMES)) {
        load_segment(rdram, voice, VOICE_LOOP_DATA, INPUT);
        decode(loop_frames, voice.byte(VOICE_LOOP_SKIP) >= 0x20, TEMPORARY);
    }
}

// A voice that stops leaves a step in the signal. `offsets`, one number for
// each bus, takes over its last products and fades out by 3% per block.
void update_offsets(const uint8_t* rdram, const Description& block, int32_t* offsets) {
    load(rdram, TEMPORARY, block.word(BLOCK_STATE), 0x100);
    if (input_hash != nullptr) {
        add_to_hash(input_hash, words_at(STATE), STATE_SIZE);
    }
    uint32_t stopped = block.word(BLOCK_LAST_MASK);
    for (uint32_t bus = 0; bus < 4; bus++) {
        int16_t* state = at(STATE) + bus;
        uint32_t sum = (uint32_t)(uint16_t)state[0] << 16 | (uint16_t)state[4];
        const int16_t* last = at(TEMPORARY) + bus;
        for (uint32_t mask = stopped; mask != 0; mask >>= 1, last += 4) {
            sum += (mask & 1) != 0 ? (uint32_t)(int32_t)*last : 0;
        }
        if (input_hash != nullptr) {
            add_to_hash(input_hash, sum);
        }
        constexpr uint32_t KEEP = 0xF850;
        sum = (uint32_t)((int32_t)sum >> 16) * KEEP + ((sum & 0xFFFF) * KEEP >> 16);
        state[0] = (int16_t)(sum >> 16);
        state[4] = (int16_t)sum;
        offsets[bus] = clamp16((int32_t)sum);
    }
}

// Surround goes to the left as it is and to the right negated, one block
// late.
void start_mix(const int32_t* offsets) {
    int16_t* surround = at(SURROUND);
    int32_t offset = offsets[2];
    for (uint32_t i = 0; i < BLOCK_SAMPLES; i++) {
        int32_t v = surround[i] + offset;
        mix[i] = ((uint32_t)clamp16(v) & 0xFFFF) | (uint32_t)clamp16(-v) << 16;
    }
    memset(surround, 0, BLOCK_BYTES);
    uint32_t aux = ((uint32_t)offsets[3] & 0xFFFF) * 0x10001U;
    Word* out = words_at(AUX);
    for (uint32_t i = 0; i < BLOCK_SAMPLES / 2; i++) {
        out[i] = aux;
    }
}

int32_t filter_4(const int16_t* samples, const int32_t* coefficients) {
    int32_t a = clamp16(mul_round(samples[0], coefficients[0]) + mul_round(samples[1], coefficients[1]));
    int32_t b = clamp16(mul_round(samples[2], coefficients[2]) + mul_round(samples[3], coefficients[3]));
    return clamp16(a + b);
}

// Delayed copies of the aux bus are added to left and right; filtered, they
// are also added to what goes into the delay line.
void add_echo(uint8_t* rdram, const Description& block) {
    uint32_t addr = block.word(BLOCK_ECHO);
    if (addr == 0) {
        return;
    }
    constexpr uint32_t SUM = 0x650, TAP = 0x7D0;
    Description echo(rdram, addr);
    load(rdram, TEMPORARY, addr, ECHO_SIZE);
    uint32_t buffer = echo.word(ECHO_BUFFER);
    int32_t length = (int32_t)echo.word(ECHO_LENGTH);
    int32_t position = (int32_t)(block.half(BLOCK_ECHO_INDEX) * BLOCK_SAMPLES);

    int16_t* sum = at(SUM);
    memset(sum, 0, BLOCK_BYTES);
    for (uint32_t tap = 0; tap < echo.half(ECHO_TAPS); tap++) {
        int32_t from = position - (int32_t)echo.word(ECHO_DELAYS + tap * 4);
        from += from < 0 ? length : 0;
        int32_t wrapped = from + (int32_t)BLOCK_SAMPLES - length;
        uint32_t size = BLOCK_BYTES;
        if (wrapped > 0) {
            size = (uint32_t)(length - from) * 2;
            load(rdram, TAP + size, buffer, (uint32_t)wrapped * 2);
        }
        load(rdram, TAP, buffer + (uint32_t)from * 2, size);
        if (input_hash != nullptr) {
            add_to_hash(input_hash, words_at(TAP), BLOCK_BYTES);
        }
        int32_t gain = (int16_t)echo.half(ECHO_TAP_GAINS + tap * 2);
        const int16_t* in = at(TAP);
        for (uint32_t i = 0; i < BLOCK_SAMPLES; i++) {
            sum[i] = (int16_t)clamp16(((in[i] * gain + 0x4000) >> 15) + sum[i]);
        }
    }

    int32_t coefficients[4], gain = (int16_t)echo.half(ECHO_GAIN);
    for (uint32_t i = 0; i < 4; i++) {
        coefficients[i] = mul_round((int16_t)echo.half(ECHO_FILTER + i * 2), gain);
    }
    // The filter continues from the last samples of the block before.
    memcpy(sum - 4, at(ECHO_HISTORY), 8);
    memcpy(at(ECHO_HISTORY), sum + BLOCK_SAMPLES - 4, 8);
    int16_t* aux = at(AUX);
    for (uint32_t i = 0; i < BLOCK_SAMPLES; i++) {
        aux[i] = (int16_t)clamp16(aux[i] + filter_4(sum + i - 3, coefficients));
    }
    store(rdram, buffer + (uint32_t)position * 2, AUX, BLOCK_BYTES);
    for (uint32_t i = 0; i < BLOCK_SAMPLES; i++) {
        mix[i] = add_halves(mix[i], ((uint32_t)sum[i] & 0xFFFF) * 0x10001U);
    }
}

// What the sound depends on and nothing else. Addresses, the place in the
// echo's delay line and fields that are not used in a given case (they hold
// leftovers) differ between runs that sound the same.
void hash_voice(const Description& voice) {
    Positions p = positions(voice);
    uint32_t last = p.start + p.step * (BLOCK_SAMPLES - 1);
    bool ends = last >= p.end << 16;
    add_to_hash(input_hash, p.base);
    add_to_hash(input_hash, p.start);
    add_to_hash(input_hash, p.step);
    add_to_hash(input_hash, ends ? p.end << 16 | p.restart : 0);
    for (uint32_t offset = 0; offset < VOICE_FRACTION; offset += 4) {
        add_to_hash(input_hash, voice.word(offset));
    }
    // Decoded, so this covers the predictors as well.
    add_to_hash(input_hash, words_at(p.base * 2), INPUT - p.base * 2);
    if (ends && p.restart < p.base) {
        // What is read of the loop, and up to 3 samples around it.
        uint32_t first = p.restart & ~3U, end = p.restart + (last >> 16) - p.end + 4;
        add_to_hash(input_hash, words_at(first * 2), ((end < p.base ? end : p.base) - first) * 2);
    }
}

// Returns where the block's output goes.
uint32_t mix_voices(uint8_t* rdram, uint32_t addr, uint32_t state) {
    Description voice(rdram, addr);
    if (voice.half(VOICE_DATA + SEGMENT_SIZE) == 0) {
        return voice.word(VOICE_OUTPUT);
    }
    for (uint32_t i = 0;; i++) {
        load_samples(rdram, voice);
        if (input_hash != nullptr) {
            hash_voice(voice);
        }
        if (i == 16) {
            store(rdram, state, LAST, 0x80);
        }
        mix_voice(voice, at(LAST) + i % 16 * 4);
        if (uint32_t output = voice.word(VOICE_OUTPUT)) {
            store(rdram, state + i / 16 * 0x80, LAST, (i % 16 + 1) * 8);
            return output;
        }
        addr += VOICE_SIZE;
        voice = Description(rdram, addr);
    }
}

} // namespace

rsp_native::MusyxHashes* rsp_native::musyx_hashes = nullptr;

bool rsp_native::musyx(uint8_t* rdram) {
    uint32_t data = RSP_MEM_W_LOAD(0xFC0 + 0x30, 0), blocks = RSP_MEM_W_LOAD(0xFC0 + 0x34, 0);
    if (!check_task(rdram, data, blocks)) {
        return false;
    }
    copy_words(words_at(0), reinterpret_cast<const Word*>(dmem), sizeof(mem));
    uint32_t state = Description(rdram, data).word(BLOCK_STATE);
    load(rdram, STATE, state + 0x100, STATE_SIZE);
    for (uint32_t i = 0; i < blocks; i++, data += BLOCK_SIZE) {
        Description block(rdram, data);
        state = block.word(BLOCK_STATE);
        if (musyx_hashes != nullptr) {
            auto& hashes = musyx_hashes->block[i];
            musyx_hashes->blocks = i + 1;
            hashes = { block.half(0), HASH_START, HASH_START };
            input_hash = &hashes.input;
            output_hash = &hashes.output;
        }
        int32_t offsets[4];
        update_offsets(rdram, block, offsets);
        start_mix(offsets);
        uint32_t output = mix_voices(rdram, data + BLOCK_VOICES, state);
        add_echo(rdram, block);
        uint32_t offset = ((uint32_t)offsets[0] & 0xFFFF) | (uint32_t)offsets[1] << 16;
        Word* out = words_at(TEMPORARY);
        for (uint32_t s = 0; s < BLOCK_SAMPLES; s++) {
            out[s] = add_halves(mix[s], offset);
        }
        store(rdram, output, TEMPORARY, BLOCK_BYTES * 2);
    }
    // The state is part of the next block's input, so it needs no hash.
    input_hash = output_hash = nullptr;
    store(rdram, state + 0x100, STATE, STATE_SIZE);
    return true;
}
