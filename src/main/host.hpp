// What the headless and the windowed executable have in common: command
// line, game registration, the callbacks that do not depend on a window.
#ifndef RE2_MAIN_HOST_HPP
#define RE2_MAIN_HOST_HPP

#include "librecomp/game.hpp"

namespace host {
    struct Options {
        const char* rom_path = nullptr;
        // Stop after this many seconds and print a report; 0 runs until the
        // executable is closed.
        int seconds = 0;
        // RDRAM size reported to the game, in MiB (4 or 8).
        int mem_mib = 4;
        // Read the ROM from its file on demand, as the 3DS does.
        bool stream = false;
    };

    // Parses argv; prints usage and returns false if there is no ROM path.
    bool parse_args(int argc, char** argv, Options& options);

    // Registers the game and its overlays with the runtime and gives it the
    // ROM. Returns false, after printing why, if the ROM is not accepted.
    bool register_game(const Options& options);

    // The configuration fields that need no window: RSP microcode, error
    // reporting, thread names. The caller adds renderer, audio, input and
    // window callbacks.
    recomp::Configuration base_configuration();

    // Starts a thread that prints one line of counters per second when
    // verbose and, if options.seconds is not 0, prints the final report
    // and ends the process when the time is up. `extra_report`, if not
    // null, is called first in the final report.
    void start_watchdog(const Options& options, void (*extra_report)());

    // rom_stream.cpp, for Options::stream.
    void use_rom_stream();
    void print_rom_stream_report();

    // Counters for the watchdog line, updated by the renderer in use.
    void count_display_list();
    void count_screen_update();

    // Game time: retraces so far / 60, the clock of the --press script.
    double game_seconds();

    // Buttons held right now by the --press script (N64 button bits), to
    // be ORed into what the controller reports. The script is a comma
    // separated list of TIME:BUTTON[+BUTTON...][:FRAMES], with TIME in
    // seconds of game time (retraces / 60) and FRAMES defaulting to 6, for
    // example "45:down,46:a,60.5:start:2". Buttons: a b z start up down
    // left right l r cup cdown cleft cright.
    uint16_t scripted_buttons();

    // recomp::start blocks, so the game is started from another thread once
    // the runtime is up. Call just before recomp::start.
    void start_game_when_ready();
}

#endif
