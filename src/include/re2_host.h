/* Host functions that the recompiled game code calls.
 *
 * This header is force-included (-include) into every file under
 * generated/funcs/. The calls come from the [[patches.hook]] entries in
 * config/re2.us.rev1.toml.
 */
#ifndef RE2_HOST_H
#define RE2_HOST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* `ctx` is the recomp_context* of the calling function. */

/* inflate_from_rom is about to inflate something: map recompiled code. */
void re2_hook_inflate(uint8_t* rdram, void* ctx);
/* boot_load_main_segment's raw cartridge read of the compressed main. */
void re2_hook_boot_rom_read(uint8_t* rdram, void* ctx);

/* Called at the top of each busy-wait loop (see the recompiler config). */
void re2_spin_wait(uint8_t* rdram, void* ctx);

/* Whether an RSP task of the movie player has been queued and has not
 * finished. Checked before each step of the movie's state machine. */
int re2_movie_task_pending(uint8_t* rdram);
/* Before the movie player compares its frame counter with the next sound's
 * frame; `which` is 0 or 1 for the first or second comparison. */
void re2_movie_sound_check(uint8_t* rdram, void* ctx, int which);

/* Host versions of five libultra thread functions (src/game/os.cpp). They
 * are "ignored" in the recompiler config, so the game calls them with the
 * recompiled-function signature and MIPS argument registers. */
void re2_osYieldThread(uint8_t* rdram, void* ctx);
void re2_osStartThread(uint8_t* rdram, void* ctx);
void re2_osCreateThread(uint8_t* rdram, void* ctx);
void re2_osStopThread(uint8_t* rdram, void* ctx);
void re2_osSetThreadPri(uint8_t* rdram, void* ctx);
/* Host version of osSpTaskStartGo (src/game/rsp.cpp), same convention. */
void re2_osSpTaskStartGo(uint8_t* rdram, void* ctx);
/* Host version of osSetEventMesg (src/game/audio.cpp), same convention. */
void re2_osSetEventMesg(uint8_t* rdram, void* ctx);
/* Host version of the game's blocking cartridge read (src/game/rom_read.cpp),
 * same convention. */
void re2_rom_read_blocking(uint8_t* rdram, void* ctx);
/* The scheduler thread received a message; logged with --trace-sched. */
void re2_trace_sched_msg(uint8_t* rdram, void* ctx);
/* Replacement for the endless loop the game's idle thread ends in. */
void idle_loop(uint8_t* rdram, void* ctx);

#ifdef __cplusplus
}
#endif

#endif
