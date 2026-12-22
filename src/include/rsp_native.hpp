#ifndef RSP_NATIVE_HPP
#define RSP_NATIVE_HPP

#include <cstdint>

// Native versions of the movie/image RSP tasks (src/game/rsp_native.cpp).
// They take their arguments from DMEM. False: not done, nothing written.
namespace rsp_native {
    using Func = bool(uint8_t* rdram);

    Func decode_frame;
    Func fill_double_buffer;
    Func resize;
}

#endif
