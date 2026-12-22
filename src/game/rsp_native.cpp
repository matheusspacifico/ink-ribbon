// Native versions of the three movie/image RSP tasks the game uses, for hosts
// where the recompiled microcode is too slow (the Old 3DS has no vector
// unit). They write exactly the bytes the microcode writes to RDRAM, which
// RE2_RSP_CHECK verifies on the PC (rsp_check.cpp). What the tasks do and how
// it was found out: docs/ROM_NOTES.md, "FMV".
//
// Each reads its arguments from the start of DMEM, as the microcode does,
// and returns false without writing anything if they are outside what it
// reproduces; the caller then runs the microcode. DMEM is left alone: no
// task depends on what the one before left there (also RE2_RSP_CHECK).
//
// RDRAM holds each big-endian 32-bit word as a host word, so the first of
// four bytes is the top one of the word. All transfers are SP DMAs, which
// work on multiples of 8 bytes at multiples of 8.
//
// For the ARM11: 32-bit arithmetic only, no heap, tables that fit its cache.
#include <cstdint>
#include <cstring>

#include "librecomp/rsp.hpp"

#include "rsp_native.hpp"

namespace {

uint32_t arg(uint32_t index) { return RSP_MEM_W_LOAD(index * 4, 0); }
uint32_t dmem_half(uint32_t addr) { return (uint16_t)RSP_MEM_H_LOAD(addr, 0); }

uint32_t* words(uint8_t* rdram, uint32_t addr) {
    return reinterpret_cast<uint32_t*>(rdram + (addr & 0xFFFFF8));
}

bool overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size) {
    a &= 0xFFFFF8;
    b &= 0xFFFFF8;
    return a < b + b_size && b < a + a_size;
}

int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// The vector unit's VMUDM: signed times unsigned fraction, rounded down.
int mul_fraction(int a, uint32_t fraction) { return (a * (int)fraction) >> 16; }

// ---------------------------------------------------------------------------
// Decode video frame

// Contribution of each luma and chroma byte to a colour, in 1/128 units.
struct ColourTables {
    uint32_t key[3];
    int32_t y[256];
    int32_t cr_r[256], cr_g[256], cb_g[256], cb_b[256];
};
ColourTables colour;

void build_colour_tables(const uint32_t* key) {
    memcpy(colour.key, key, sizeof(colour.key));
    for (int i = 0; i < 256; i++) {
        int chroma = (i << 7) - 0x4000;
        colour.y[i] = mul_fraction(i << 7, key[2] >> 16);
        colour.cr_r[i] = mul_fraction(chroma, key[0] >> 16);
        colour.cr_g[i] = mul_fraction(chroma, key[0] & 0xFFFF);
        colour.cb_g[i] = mul_fraction(chroma, key[1] >> 16);
        colour.cb_b[i] = mul_fraction(chroma, key[1] & 0xFFFF);
    }
}

inline uint32_t rgba(int y, int r, int g, int b) {
    return (uint32_t)clamp255((y + r) >> 7) << 24 | (uint32_t)clamp255((y + g) >> 7) << 16 |
           (uint32_t)clamp255((y + b) >> 7) << 8;
}

// Two pixels of two rows, which share their chroma. The shifts select the
// bytes in the words.
template <int LumaShift, int ChromaShift>
inline void decode_block(uint32_t luma0, uint32_t luma1, uint32_t cb_word, uint32_t cr_word,
                         uint32_t* out0, uint32_t* out1) {
    const ColourTables& t = colour;
    uint32_t cb = (cb_word >> ChromaShift) & 0xFF, cr = (cr_word >> ChromaShift) & 0xFF;
    int r = t.cr_r[cr], g = -t.cr_g[cr] - t.cb_g[cb], b = t.cb_b[cb];
    out0[0] = rgba(t.y[(luma0 >> (LumaShift + 8)) & 0xFF], r, g, b);
    out0[1] = rgba(t.y[(luma0 >> LumaShift) & 0xFF], r, g, b);
    out1[0] = rgba(t.y[(luma1 >> (LumaShift + 8)) & 0xFF], r, g, b);
    out1[1] = rgba(t.y[(luma1 >> LumaShift) & 0xFF], r, g, b);
}

} // namespace

// Three planes, luma at full size and chroma at half size both ways, to
// 32-bit RGBA. Each pass of the microcode does two rows.
//
// Alpha is 0, except at the start of the first row of each pass. The
// microcode loads twice as much chroma as it uses, and what is beyond 128
// bytes of Cr lands in the output row, where the colours are written over it
// but the alpha is not.
//
// The game asks for two pairs of rows per pass, but the microcode loads and
// stores only one: the second is computed from bytes that are not luma and
// ends up in DMEM that is never copied out. It is skipped here.
bool rsp_native::decode_frame(uint8_t* rdram) {
    uint32_t luma = arg(0), cb = arg(1), cr = arg(2), out = arg(3);
    uint32_t width = arg(4), pairs = arg(6), passes = arg(7), out_dma = arg(8), out_step = arg(9);
    uint32_t key[3] = { arg(0x10), arg(0x11), arg(0x12) & 0xFFFF0000 };
    uint32_t row_bytes = width * 4;

    // Widths for which the microcode's DMEM buffers do not run into each
    // other; the output DMA must be two whole rows.
    if (width == 0 || width > 256 || width % 16 != 0 || pairs < 1 || pairs > 2 || passes == 0 || passes > 512 ||
        (out_dma & 0xFFFFF) != (0x1000 | (row_bytes - 1))) {
        return false;
    }
    // Chroma centre 0x4000 and a limit of 0x7F80 (255). With luma scaled to
    // at most 0x9FFF/0x10000 no sum before the last one can saturate.
    if (dmem_half(0x50) != 0x4000 || dmem_half(0x56) != 0x7F80 || (key[2] >> 16) > 0x9FFF ||
        (key[0] & 0xFFFF) > 0x8000) {
        return false;
    }
    uint32_t out_row = row_bytes + ((out_dma >> 20) & 0xFF8);
    if ((out_step & 7) != 0 || out_step > 0x10000) {
        return false;
    }
    uint32_t out_size = out_step * (passes - 1) + out_row * 2;
    if (overlap(out, out_size, luma, width * 2 * passes) || overlap(out, out_size, cb, width / 2 * passes + width) ||
        overlap(out, out_size, cr, width / 2 * passes + width)) {
        return false;
    }

    if (memcmp(key, colour.key, sizeof(key)) != 0) {
        build_colour_tables(key);
    }
    for (uint32_t pass = 0; pass < passes; pass++) {
        const uint32_t* luma0 = words(rdram, luma);
        const uint32_t* luma1 = luma0 + width / 4;
        const uint32_t* cb_in = words(rdram, cb);
        const uint32_t* cr_in = words(rdram, cr);
        uint32_t* out0 = words(rdram, out);
        uint32_t* out1 = out0 + out_row / 4;
        for (uint32_t x = 0; x < width; x += 8) {
            uint32_t cb_word = *cb_in++, cr_word = *cr_in++;
            uint32_t a = luma0[0], b = luma1[0];
            decode_block<16, 24>(a, b, cb_word, cr_word, out0, out1);
            decode_block<0, 16>(a, b, cb_word, cr_word, out0 + 2, out1 + 2);
            a = luma0[1];
            b = luma1[1];
            decode_block<16, 8>(a, b, cb_word, cr_word, out0 + 4, out1 + 4);
            decode_block<0, 0>(a, b, cb_word, cr_word, out0 + 6, out1 + 6);
            luma0 += 2;
            luma1 += 2;
            out0 += 8;
            out1 += 8;
        }
        cr_in = words(rdram, cr);
        out0 = words(rdram, out);
        for (uint32_t i = 32; i < width / 4; i++) {
            *out0++ |= cr_in[i] & 0xFF;
        }
        luma += width * 2;
        cb += width / 2;
        cr += width / 2;
        out += out_step;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Fill double buffer

// Makes every byte of the second picture the average of itself and the same
// byte of the first, rounded down: each movie frame is blended with the one
// before it.
bool rsp_native::fill_double_buffer(uint8_t* rdram) {
    uint32_t in = arg(0), out = arg(1), pass_bytes = arg(2), rows = arg(3), passes = arg(4);
    uint32_t row_dma = arg(6), step = arg(7);
    uint32_t row_bytes = ((row_dma & 0xFFF) | 7) + 1;
    uint32_t pitch = row_bytes + ((row_dma >> 20) & 0xFF8);

    // Of the constants the microcode uses only the two at 0x26 and 0x28: 1
    // and one half.
    if (rows == 0 || rows > 256 || (row_dma & 0x800FF000) != 0 || row_bytes * rows > 0x800 ||
        pass_bytes != row_bytes * rows || passes == 0 || passes > 512 || (step & 7) != 0 || step > 0x10000 ||
        dmem_half(0x26) != 1 || dmem_half(0x28) != 0x8000) {
        return false;
    }
    uint32_t size = step * (passes - 1) + pitch * rows;
    if (overlap(in, size, out, size)) {
        return false;
    }

    for (uint32_t pass = 0; pass < passes; pass++) {
        for (uint32_t row = 0; row < rows; row++) {
            const uint32_t* a = words(rdram, in + row * pitch);
            uint32_t* b = words(rdram, out + row * pitch);
            for (const uint32_t* end = a + row_bytes / 4; a != end; a += 2, b += 2) {
                uint32_t a0 = a[0], a1 = a[1], b0 = b[0], b1 = b[1];
                b[0] = (a0 & b0) + (((a0 ^ b0) >> 1) & 0x7F7F7F7F);
                b[1] = (a1 & b1) + (((a1 ^ b1) >> 1) & 0x7F7F7F7F);
            }
        }
        in += step;
        out += step;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Resize

namespace {

constexpr uint32_t IN_ROW = 320 * 3; // the microcode has this width built in
constexpr uint32_t OUT_AT = IN_ROW * 2;
constexpr uint32_t MAX_WIDTH = 1024;

// Laid out like the microcode's DMEM: two rows of 24-bit pixels, then the
// output row. That matters because the last pixels of a row are sampled
// beyond column 319: from the start of the next row, and, for the lower of
// the two rows, from the start of the output.
uint32_t resize_words[(OUT_AT + MAX_WIDTH * 2) / 4];
uint8_t* const resize_buffer = reinterpret_cast<uint8_t*>(resize_words);

struct ResizeRow {
    uint32_t width;    // multiple of 8
    uint32_t x, x_step;
    uint32_t y_weight; // 0..0x7FFF
    int threshold;
};

// Carried from one group of 8 pixels to the next, and from row to row.
struct DitherState {
    int left[3];     // the previous pixel, with what had been added to it
    int added[8][3]; // what each pixel of the previous group got
};

inline int sample(const uint8_t* p, uint32_t w00, uint32_t w10, uint32_t w01, uint32_t w11) {
    return (int)((p[0] * w00 >> 16) + (p[3] * w10 >> 16) + (p[IN_ROW] * w01 >> 16) + (p[IN_ROW + 3] * w11 >> 16));
}

// Rounds a channel to 5 bits. The microcode adds 4 to each, except where the
// pixel differs from its left neighbour by less than a threshold in all
// three channels: there it adds the neighbour's low bits. In every
// run logged so far the threshold was 0, which makes that never happen.
template <bool Dither>
void resize_row(const ResizeRow& row, DitherState& state) {
    uint32_t x = row.x;
    uint32_t y1 = row.y_weight, y0 = 0x7FFF - y1;
    uint8_t* out = resize_buffer + OUT_AT;
    for (uint32_t i = 0; i < row.width; i++) {
        const uint8_t* p = resize_buffer + (x >> 16) * 3;
        uint32_t x1 = (x & 0xFFFF) >> 1, x0 = 0x7FFF - x1;
        uint32_t w00 = (x0 * y0 >> 16) * 4, w10 = (x1 * y0 >> 16) * 4;
        uint32_t w01 = (x0 * y1 >> 16) * 4, w11 = (x1 * y1 >> 16) * 4;
        int c[3] = { sample(p, w00, w10, w01, w11), sample(p + 1, w00, w10, w01, w11),
                     sample(p + 2, w00, w10, w01, w11) };
        x += row.x_step;

        int add[3] = { 4, 4, 4 };
        if (Dither) {
            bool similar = true;
            for (int k = 0; k < 3; k++) {
                int difference = c[k] - state.left[k];
                similar = similar && (difference < 0 ? -difference : difference) < row.threshold;
            }
            for (int k = 0; k < 3; k++) {
                if (similar) {
                    add[k] = state.left[k] & 7;
                }
                state.left[k] = c[k] + state.added[i % 8][k];
                state.added[i % 8][k] = add[k];
            }
        }
        int b = c[0] + add[0], g = c[1] + add[1], r = c[2] + add[2];
        b = b > 255 ? 255 : b;
        g = g > 255 ? 255 : g;
        r = r > 255 ? 255 : r;
        uint32_t pixel = (uint32_t)((r & 0xF8) << 8 | (g & 0xF8) << 3 | (b & 0xF8) >> 2 | 1);
        out[0] = (uint8_t)(pixel >> 8);
        out[1] = (uint8_t)pixel;
        out += 2;
    }
}

} // namespace

// Bilinear scaling of a 320-pixel-wide picture of 24-bit pixels (blue first)
// to 16-bit RGBA with alpha 1. Positions and steps are 16.16.
bool rsp_native::resize(uint8_t* rdram) {
    uint32_t in = arg(0), out = arg(1), out_width = arg(2), rows = arg(3);
    uint32_t x_step = arg(4), y_step = arg(5), out_step = arg(6), x = arg(8), y = arg(9);
    static const uint32_t CONSTANTS[6] = { 0xFFFF7FFF, 0x00030004, 0x000100F8, 0x40000008, 0x00800007, 0x800000FF };

    uint32_t groups = (out_width + 7) / 8;
    if (out_width == 0 || out_width > MAX_WIDTH || rows == 0 || rows > 1024 || x_step > 0x100000 ||
        y_step > 0x100000 || x > 0x1000000 || y > 0x10000000 || (in & 7) != 0 || (out_step & 7) != 0 ||
        out_step > 0x10000) {
        return false;
    }
    for (uint32_t i = 0; i < 6; i++) {
        if (arg(0x10 + i) != CONSTANTS[i]) {
            return false;
        }
    }
    // Eight steps, and the distance between the two rows.
    if (arg(0x16) != x_step * 8 || dmem_half(0x60) != IN_ROW) {
        return false;
    }
    // What is sampled from the output must be of an earlier group.
    uint32_t last_x = (x + x_step * (groups * 8 - 1)) >> 16;
    if (last_x > 640 || (last_x + 1) * 3 + 3 + IN_ROW > OUT_AT + (groups - 1) * 16) {
        return false;
    }
    uint32_t out_bytes = ((out_width * 2 - 1) | 7) + 1;
    uint32_t first_row = y >> 16, last_row = (y + y_step * (rows - 1)) >> 16;
    if (overlap(in + first_row * IN_ROW, (last_row - first_row + 2) * IN_ROW, out, out_step * (rows - 1) + out_bytes)) {
        return false;
    }

    ResizeRow row{};
    row.x = x;
    row.x_step = x_step;
    row.threshold = (int16_t)dmem_half(0x62);
    // The pixels that fill up the last group are not copied out; they only
    // matter as neighbours.
    row.width = row.threshold > 0 ? groups * 8 : out_width;
    DitherState state{};
    // The microcode does not initialise the first pixel's left neighbour: it
    // is what the task header has there (the stack address, 0).
    for (uint32_t k = 0; k < 3; k++) {
        state.left[k] = (int16_t)dmem_half(0xFE0 + k * 2);
    }

    for (uint32_t i = 0; i < rows; i++) {
        const uint32_t* src = words(rdram, in + (y >> 16) * IN_ROW);
        for (uint32_t w = 0; w < OUT_AT / 4; w++) {
            resize_words[w] = __builtin_bswap32(src[w]);
        }
        row.y_weight = (y & 0xFFFF) >> 1;
        if (row.threshold > 0) {
            resize_row<true>(row, state);
        }
        else {
            resize_row<false>(row, state);
        }
        uint32_t* dst = words(rdram, out);
        for (uint32_t w = 0; w < out_bytes / 4; w++) {
            dst[w] = __builtin_bswap32(resize_words[OUT_AT / 4 + w]);
        }
        y += y_step;
        out += out_step;
    }
    return true;
}
