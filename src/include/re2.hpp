#ifndef RE2_HPP
#define RE2_HPP

#include <cstddef>
#include <cstdint>

#include "librecomp/rsp.hpp"

namespace re2 {
    // Extra logging, set by --verbose.
    extern bool verbose;
    // Log every scheduler message and task start, set by --trace-sched.
    extern bool trace_sched;
    // Milliseconds since the process started, for log lines.
    uint32_t now_ms();

    // overlays.cpp
    void register_overlays();

    // rsp.cpp
    RspUcodeFunc* get_rsp_microcode(const OSTask* task);
    // RSP tasks the game has started, by kind, and the microcode running now
    // (null if none).
    struct TaskCounts {
        uint32_t display_lists, audio, movie;
        const char* running;
    };
    TaskCounts task_counts();
    // How many times each recompiled microcode has run, to stdout.
    void print_rsp_counts();

    // audio.cpp: the audio interrupt, paced by the host's output.
    // `frames_remaining` returns how many frames, at the game's rate, have
    // been handed over and not played yet.
    void start_audio_pacer(size_t (*frames_remaining)());
    void audio_set_rate(uint32_t rate);
    // Call for every buffer the game queues (osAiSetNextBuffer).
    void audio_buffer_received(size_t frames);

    // trace.cpp
    void install_crash_report();
    void print_trace();
    void print_thread_stacks();
    // Tags the calling host thread's trace entries with a game thread id.
    void set_trace_thread(int id);
}

#endif
