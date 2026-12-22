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
#define TRACE_ENTRY() RT64_3DS_PREEMPT_CHECK(rdram)
#elif RE2_TRACE
void re2_trace_enter(const char* name);
#define TRACE_ENTRY() re2_trace_enter(__func__);
#else
#define TRACE_ENTRY()
#endif
#define TRACE_RETURN()

#ifdef __cplusplus
}
#endif

#endif
