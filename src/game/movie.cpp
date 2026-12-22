// The movie player's sounds (overlay 2, 0x801806F4; docs/ROM_NOTES.md, "How a
// movie is driven").
#include "recomp.h"

#include "re2_host.h"

// Hook just before each of the two comparisons of the movie's frame counter
// ($a0, always even) with the frame the next sound is scheduled for ($v0).
// The game starts the sound only if they are equal and checks once per
// decoded frame. When decoding is slow the counter moves by more than one
// frame between checks; a frame that was skipped would leave that sound, and
// every later one of the movie, unplayed. So a scheduled frame passed since
// the previous check counts as reached.
extern "C" void re2_movie_sound_check(uint8_t* rdram, void* ctx_, int which) {
    (void)rdram;
    recomp_context* ctx = (recomp_context*)ctx_;
    // The counter at the previous check, for each of the two. Only the movie
    // player's thread comes here.
    static int32_t previous[2] = { 0, 0 };
    int32_t now = (int32_t)ctx->r4;
    int32_t scheduled = (int32_t)ctx->r2;
    // A counter that went back belongs to a new movie: nothing was skipped.
    if (now > previous[which] && scheduled > previous[which] && scheduled < now) {
        ctx->r4 = ctx->r2;
    }
    previous[which] = now;
}
