#ifndef RSP_NATIVE_HPP
#define RSP_NATIVE_HPP

#include <cstdint>

// Native versions of the RSP tasks the game uses: movies and images in
// src/game/rsp_native.cpp, sound in src/game/musyx_native.cpp.
// They take their arguments from DMEM. False: not done, nothing written.
namespace rsp_native {
    using Func = bool(uint8_t* rdram);

    Func decode_frame;
    Func fill_double_buffer;
    Func resize;
    Func musyx;

    // If musyx_hashes is set, musyx() fills it in: for each block of 192
    // samples, a hash of everything its output depends on and one of what it
    // wrote. Which blocks a task holds depends on timing, so two runs can only
    // be compared block by block, where the inputs' hashes are the same.
    struct MusyxHashes {
        static constexpr uint32_t MAX_BLOCKS = 16;
        uint32_t blocks;
        struct { uint32_t voices, input, output; } block[MAX_BLOCKS];
    };
    extern MusyxHashes* musyx_hashes;
}

#endif
