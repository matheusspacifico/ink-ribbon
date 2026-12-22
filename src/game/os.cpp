// libultra functions the game calls that the runtime does not provide, or
// provides in a form that does not cover this game.
#include <cassert>

#include "recomp.h"
#include "ultramodern/ultramodern.hpp"

#include "re2_host.h"

// --- Threads ---------------------------------------------------------------
//
// This game switches between its main loops by changing thread priorities
// from a manager thread, and it calls osStartThread on threads that are
// already started, including the calling thread itself (seen by logging
// these calls during boot). ultramodern's versions assume the usual pattern:
//
//   - osStartThread puts the thread on the run queue unconditionally. A
//     thread that is running or blocked then sits in two places at once and
//     the run queue's links are overwritten the next time it blocks.
//   - osSetThreadPri on another thread uses thread_queue_remove, which only
//     finds a thread at the head of its queue.
//   - osStopThread on another thread is an assert.
//   - osYieldThread is an assert.
//   - osCreateThread on a thread that was created before leaves the old host
//     thread parked for ever. The game re-creates threads 4 and 5 at every
//     change of scene; the 3DS allows 32 host threads and the game ended in
//     abort() after two movies.
//
// The versions below follow libultra's logic (ultralib src/os/startthread.c,
// setthreadpri.c, stopthread.c, yieldthread.c) using ultramodern's public
// queue functions. Where a thread is, is read from its `queue` field:
//
//   running_queue   ready to run
//   a message queue blocked on it
//   null            the running thread, or stopped / not started yet
namespace {

using ThreadPtr = PTR(OSThread);
using QueuePtr = PTR(PTR(OSThread));

// Threads taken off a queue while it is rearranged. The game has ten; these
// functions run several times a frame, so no heap.
struct ThreadList {
    static constexpr int MAX = 32;
    ThreadPtr threads[MAX];
    int count = 0;

    void add(ThreadPtr t) {
        assert(count < MAX);
        threads[count++] = t;
    }
    // Puts them back last-first, which keeps the order of equal priorities.
    void put_back(uint8_t* rdram, QueuePtr queue) {
        while (count > 0) {
            ultramodern::thread_queue_insert(rdram, queue, threads[--count]);
        }
    }
};

// Takes `t` out of `queue`, leaving the other threads in their order.
// ultramodern only offers pop and priority-ordered insert, and inserts a
// thread ahead of others with the same priority, so the remaining threads
// are put back last-first.
void queue_remove(uint8_t* rdram, QueuePtr queue, ThreadPtr t) {
    ThreadList others;
    while (!ultramodern::thread_queue_empty(rdram, queue)) {
        ThreadPtr p = ultramodern::thread_queue_pop(rdram, queue);
        if (p != t) {
            others.add(p);
        }
    }
    others.put_back(rdram, queue);
    TO_PTR(OSThread, t)->queue = NULLPTR;
}

} // namespace

extern "C" void osCreateThread_recomp(uint8_t* rdram, recomp_context* ctx);

extern "C" void re2_osCreateThread(uint8_t* rdram, void* ctx_) {
    // Every thread structure used so far, and the host thread that was made
    // for it. The structure's own pointer alone is not enough: the first time
    // the memory holds whatever the game left there. The runtime clears it
    // when a thread ends by itself. Game threads run one at a time, so no lock.
    struct Known {
        ThreadPtr thread;
        UltraThreadContext* context;
    };
    static Known known[ThreadList::MAX];
    static int count = 0;

    recomp_context* ctx = (recomp_context*)ctx_;
    ThreadPtr t_ = (ThreadPtr)ctx->r4;
    OSThread* t = TO_PTR(OSThread, t_);
    Known* entry = nullptr;
    for (int i = 0; i < count; i++) {
        if (known[i].thread == t_) {
            entry = &known[i];
        }
    }
    if (entry == nullptr) {
        assert(count < ThreadList::MAX);
        entry = &known[count++];
        *entry = { t_, nullptr };
    }

    if (entry->context != nullptr && t->context == entry->context && t_ != ultramodern::this_thread()) {
        // On the N64 the old thread is simply forgotten. Here it is taken off
        // its queue and woken: it finds that it is no longer the structure's
        // thread, and unwinds and ends (ultramodern, wait_for_resumed).
        if (t->queue != NULLPTR) {
            queue_remove(rdram, t->queue, t_);
        }
        t->state = OSThreadState::STOPPED; // or osDestroyThread looks for its queue
        osDestroyThread(rdram, t_);
    }
    osCreateThread_recomp(rdram, ctx);
    entry->context = t->context;
}

extern "C" void re2_osStartThread(uint8_t* rdram, void* ctx_) {
    recomp_context* ctx = (recomp_context*)ctx_;
    ThreadPtr t_ = (ThreadPtr)ctx->r4;
    ThreadPtr self = ultramodern::this_thread();

    // The start-up host thread is not a game thread: let ultramodern start
    // the game's first thread the way it expects to.
    if (self == NULLPTR) {
        osStartThread(rdram, t_);
        return;
    }
    // Running, ready or blocked: nothing to start.
    if (t_ == self || TO_PTR(OSThread, t_)->queue != NULLPTR) {
        return;
    }
    ultramodern::schedule_running_thread(rdram, t_);
    ultramodern::check_running_queue(rdram);
}

extern "C" void re2_osStopThread(uint8_t* rdram, void* ctx_) {
    recomp_context* ctx = (recomp_context*)ctx_;
    ThreadPtr t_ = (ThreadPtr)ctx->r4;
    ThreadPtr self = ultramodern::this_thread();

    if (t_ == NULLPTR || t_ == self) {
        // Stopping itself: ultramodern runs the next thread and parks this
        // one until osStartThread schedules it again.
        osStopThread(rdram, NULLPTR);
        return;
    }
    // Stopping another thread: take it off whatever queue it is on. If it
    // was blocked on a message queue, it re-checks the queue when it is
    // started again.
    OSThread* t = TO_PTR(OSThread, t_);
    if (t->queue != NULLPTR) {
        queue_remove(rdram, t->queue, t_);
    }
}

extern "C" void re2_osSetThreadPri(uint8_t* rdram, void* ctx_) {
    recomp_context* ctx = (recomp_context*)ctx_;
    ThreadPtr t_ = (ThreadPtr)ctx->r4;
    OSPri pri = (OSPri)ctx->r5;
    ThreadPtr self = ultramodern::this_thread();

    if (t_ == NULLPTR) {
        t_ = self;
    }
    OSThread* t = TO_PTR(OSThread, t_);
    if (t->priority == pri) {
        return;
    }
    t->priority = pri;
    // A thread waiting in a queue has to move to its new place in it.
    if (t_ != self && t->queue != NULLPTR) {
        QueuePtr queue = t->queue;
        queue_remove(rdram, queue, t_);
        ultramodern::thread_queue_insert(rdram, queue, t_);
    }
    // Something ready may now outrank the caller.
    ultramodern::check_running_queue(rdram);
}

// osYieldThread: go to the back of the run queue, behind threads of the same
// priority, and run whatever is first.
//
// Events from the host side (retrace, task done, DMA done) only reach the
// game's message queues when a game thread enters the runtime, so one
// pending event is delivered first; otherwise a thread that spins on
// osYieldThread waiting for an event would never see it. The call does not
// sleep, so such a loop occupies a host core while it spins.
extern "C" void re2_osYieldThread(uint8_t* rdram, void* ctx) {
    (void)ctx;
    ultramodern::wait_for_external_message_timed(rdram, 0);

    // Inserting this thread first and the others after it (last-first)
    // leaves it behind every thread of equal priority.
    ThreadList others;
    while (!ultramodern::thread_queue_empty(rdram, ultramodern::running_queue)) {
        others.add(ultramodern::thread_queue_pop(rdram, ultramodern::running_queue));
    }
    ultramodern::thread_queue_insert(rdram, ultramodern::running_queue, ultramodern::this_thread());
    others.put_back(rdram, ultramodern::running_queue);
    ultramodern::run_next_thread_and_wait(rdram);
}

// Busy-wait loops (hooked in config/re2.us.rev1.toml): wait up to a
// millisecond for an event from the host side, deliver it, and let any
// thread that now outranks the caller run. Threads of lower or equal
// priority do not get a turn, the same as on the N64, where only an
// interrupt could take the CPU away from such a loop.
extern "C" void yield_self_1ms(uint8_t* rdram);    // ultramodern, scheduling.cpp

extern "C" void re2_spin_wait(uint8_t* rdram, void* ctx) {
    (void)ctx;
    yield_self_1ms(rdram);
}

// The game's first thread (0x8004D190) sets things up, starts the other
// threads and then calls an endless loop at 0x80000518: it is the idle
// thread. On the host it must sleep instead, and it is also where events
// from the host side get delivered when every other thread is blocked.
// pause_self (ultramodern) does exactly that and never returns.
extern "C" void idle_loop(uint8_t* rdram, void* ctx) {
    (void)ctx;
    pause_self(rdram);
}

// --- Functions N64Recomp leaves to the runtime that librecomp lacks --------

// osPfsInit(queue, pfs, channel): the older form of osPfsInitPak. Answer as
// librecomp does for every other Controller Pak call: no pak inserted.
extern "C" void osPfsInit_recomp(uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    ctx->r2 = 1; // PFS_ERR_NOPACK
}

// osDpGetCounters(u32 counters[4]): RDP clock, buffer-busy, pipe-busy and
// TMEM-load counters. There is no RDP to time; report zeros.
extern "C" void osDpGetCounters_recomp(uint8_t* rdram, recomp_context* ctx) {
    gpr out = ctx->r4;
    for (int i = 0; i < 4; i++) {
        MEM_W(i * 4, out) = 0;
    }
}
