/* Included by every recompiled file when N64Recomp runs with
 * trace_mode = true, which puts TRACE_ENTRY() at the top of each function
 * and TRACE_RETURN() before each return.
 *
 * With RE2_TRACE on, entries go into a ring of recent function names that
 * src/game/trace.cpp prints when the process dies. On the 3DS the entry is
 * rt64-3ds's preemption check: a load, a compare and a branch, and a switch
 * of game threads when the runtime has raised the flag. Otherwise both
 * expand to nothing.
 */
#ifndef RE2_TRACE_H
#define RE2_TRACE_H

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__3DS__)
#include "rt64_3ds_preempt.h"
#if RE2_TRACE
/* The running function's name, for the bring-up report (status_3ds.cpp) and
 * rt64-3ds's sampling profile. */
extern const char* volatile recomp3ds_trace_func;
#define TRACE_ENTRY() \
    RT64_3DS_PREEMPT_CHECK(rdram) \
    const char* const re2_trace_caller = recomp3ds_trace_func; \
    recomp3ds_trace_func = __func__;
#define TRACE_RETURN() recomp3ds_trace_func = re2_trace_caller;
#else
#define TRACE_ENTRY() RT64_3DS_PREEMPT_CHECK(rdram)
#endif
#elif RE2_PREEMPT
/* The 3DS's preemption at every event (settings.ini: audio_mode=2,
 * dbg_preempt_audio_ms=1000), on the PC build that uses the 3DS's runtime:
 * tools/build_pc.sh --3ds-preempt. */
#include <stdint.h>
extern uint32_t ultramodern_preempt_pending;
void ultramodern_preempt(uint8_t* rdram);
void re2_trace_enter(const char* name);
#define TRACE_ENTRY() \
    if (__atomic_load_n(&ultramodern_preempt_pending, __ATOMIC_RELAXED)) ultramodern_preempt(rdram); \
    re2_trace_enter(__func__);
#elif RE2_TRACE
void re2_trace_enter(const char* name);
#define TRACE_ENTRY() re2_trace_enter(__func__);
#else
#define TRACE_ENTRY()
#endif
#ifndef TRACE_RETURN
#define TRACE_RETURN()
#endif

#ifdef __cplusplus
}
#endif

#endif
