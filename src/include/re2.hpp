#ifndef RE2_HPP
#define RE2_HPP

#include <cstddef>
#include <cstdint>

#include "librecomp/rsp.hpp"

#include "rsp_native.hpp"

namespace re2 {
    // Extra logging, set by --verbose.
    extern bool verbose;
    // Log every scheduler message and task start, set by --trace-sched.
    extern bool trace_sched;
    // Milliseconds since the process started, for log lines.
    uint32_t now_ms();
    // For timing something that takes less than an hour: the time since a
    // timer_start(), in microseconds.
    uint32_t timer_start();
    uint32_t timer_elapsed_us(uint32_t start);

    // overlays.cpp
    void register_overlays();

    // rsp.cpp
    RspUcodeFunc* get_rsp_microcode(const OSTask* task);
    // Run the microcode even where there is a native version of it.
    extern bool use_recompiled_rsp;
    // If set, called before each task runs, with DMEM as the task will find
    // it. Must leave DMEM and RDRAM as they were. rsp_check.cpp has one for
    // the PC hosts.
    struct RspCheckTask {
        const char* name;
        RspUcodeFunc* recompiled;
        rsp_native::Func* native; // null if there is none
        uint32_t data_size;       // DMEM below this was loaded for this task
    };
    using RspCheck = void(uint8_t* rdram, uint32_t ucode_addr, const RspCheckTask& task);
    extern RspCheck* rsp_check;
    // RSP tasks the game has started, by kind, and the microcode running now
    // (null if none).
    struct TaskCounts {
        uint32_t display_lists, audio, movie;
        const char* running;
        // Retraces on which the movie player waited for one of its tasks.
        uint32_t movie_waits;
    };
    TaskCounts task_counts();
    // Time spent in each microcode or its native version, from start to end as a clock
    // sees it: time the SP task thread was preempted counts too.
    struct MicrocodeTime {
        const char* name;
        uint32_t runs, average_us, max_us;
        uint32_t not_native; // runs the native version left to the microcode
    };
    // Fills in the ones that have run; returns how many.
    size_t microcode_times(MicrocodeTime* out, size_t max);
    // How many times each microcode has run, to stdout.
    void print_rsp_counts();

    // rsp_check.cpp (PC only)
    RspCheck check_rsp_task;
    void print_rsp_check();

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
    // That id, or -1 on a host thread.
    int trace_thread();
}

#endif
