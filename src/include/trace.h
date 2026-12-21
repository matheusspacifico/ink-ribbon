/* Included by every recompiled file when N64Recomp runs with
 * trace_mode = true, which puts TRACE_ENTRY() at the top of each function
 * and TRACE_RETURN() before each return.
 *
 * With RE2_TRACE on, entries go into a ring of recent function names that
 * src/game/trace.cpp prints when the process dies. Otherwise both expand to
 * nothing.
 */
#ifndef RE2_TRACE_H
#define RE2_TRACE_H

#ifdef __cplusplus
extern "C" {
#endif

#if RE2_TRACE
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
