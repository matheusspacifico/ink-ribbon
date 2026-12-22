// Bring-up report, independent of the platform's log: what the game is doing,
// on the touch screen and in sdmc:/3ds/ink-ribbon/status.txt. The file is
// opened and closed for every line, so it survives a freeze or a power-off.
#ifndef INK_RIBBON_STATUS_3DS_HPP
#define INK_RIBBON_STATUS_3DS_HPP

#include <cstddef>
#include <cstdint>

namespace status {
    // Starts a new status.txt and the reporting thread. Call first in main.
    void start();
    // One line, with the time, to status.txt only. Once the game has started
    // it is written within a second or so, by the reporting thread.
    void note(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
    // From now on the game's memory can be read and the screen written.
    void game_started(uint8_t* rdram);
    // Samples of a buffer the game has just queued.
    void audio_buffer(const int16_t* samples, size_t count);
}

#endif
