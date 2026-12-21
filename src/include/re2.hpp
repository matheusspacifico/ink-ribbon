#ifndef RE2_HPP
#define RE2_HPP

#include <cstdint>

#include "librecomp/rsp.hpp"

namespace re2 {
    // Extra logging, set by --verbose.
    extern bool verbose;

    // overlays.cpp
    void register_overlays();

    // rsp.cpp
    RspUcodeFunc* get_rsp_microcode(const OSTask* task);

    // trace.cpp
    void install_crash_report();
    void print_trace();
    void print_thread_stacks();
    // Tags the calling host thread's trace entries with a game thread id.
    void set_trace_thread(int id);
}

#endif
