// The game's blocking cartridge read (0x80088764, called by rom_read and so
// by everything that loads a file).
//
// The original splits the read into 4 KiB DMAs, so that MusyX, which reads
// its samples from the cartridge for every block of sound, gets its own in
// between. But all completions go through one queue and one relay thread
// (thread 9, 0x80088668), which cannot tell a read from an item of a MusyX
// list, and every thread that waits for a read waits on the same queue. A
// read that completes while a list is running makes the relay start the
// list's next item, or report the list complete, one DMA early; of two
// waiting readers the one with the higher priority gets the first message,
// whoever it was for. With a cartridge that is a matter of microseconds.
// With an SD card it is tens of milliseconds, in which something would use
// data that is not there yet.
//
// So here each read has a message queue of its own, and the relay only ever
// sees MusyX's lists. The runtime does the splitting
// (patches/N64ModernRuntime-3ds/0003-*). docs/RECOMP_DESIGN.md, section 6.
#include <atomic>
#include <cstdio>
#include <cstdlib>

#include "recomp.h"
#include "librecomp/addresses.hpp"
#include "ultramodern/ultramodern.hpp"

#include "re2_host.h"

// librecomp's (src/pi.cpp), which has no header for it.
void do_dma(RDRAM_ARG PTR(OSMesgQueue) mq, gpr rdram_address, uint32_t physical_addr, uint32_t size, uint32_t direction);

namespace {

// Where completions arrive. In the runtime's heap, outside the game's memory,
// and never freed: a thread can be re-created while it waits (os.cpp,
// re2_osCreateThread), and the message for its read still comes, some time
// later. Such a queue is used again once the message is in it.
struct ReadQueue {
    PTR(OSMesgQueue) mq = NULLPTR;
    std::atomic<bool> waiting{ false };     // a thread waits for it
    std::atomic<bool> abandoned{ false };   // the thread ended before the message came
};
constexpr int MAX_READS = 16;   // the game has ten threads
ReadQueue queues[MAX_READS];

// Only one game thread runs at a time, so no lock.
ReadQueue& acquire(uint8_t* rdram) {
    for (ReadQueue& q : queues) {
        if (q.waiting || (q.abandoned && TO_PTR(OSMesgQueue, q.mq)->validCount == 0)) {
            continue;
        }
        if (q.mq == NULLPTR) {
            recomp_context alloc{};
            alloc.r4 = sizeof(OSMesgQueue) + sizeof(OSMesg);
            recomp_alloc(rdram, &alloc);
            q.mq = (PTR(OSMesgQueue))alloc.r2;
        }
        osCreateMesgQueue(rdram, q.mq, (PTR(OSMesg))(q.mq + sizeof(OSMesgQueue)), 1);
        q.waiting = true;
        q.abandoned = false;
        return q;
    }
    fprintf(stderr, "[rom] more than %d reads at once\n", MAX_READS);
    std::abort();
}

// Gives the queue back, also when the runtime ends the thread with an
// exception while it waits. That runs beside the game threads, so the order
// of the two matters: acquire() must not see a queue as free in between.
struct Release {
    ReadQueue& q;
    bool received = false;
    ~Release() {
        q.abandoned = !received;
        q.waiting = false;
    }
};

} // namespace

// (destination, cartridge offset, size)
extern "C" void re2_rom_read_blocking(uint8_t* rdram, void* ctx_) {
    recomp_context* ctx = (recomp_context*)ctx_;
    gpr dest = ctx->r4;
    uint32_t physical = ((uint32_t)ctx->r5 | recomp::rom_base) & 0x1FFFFFFF;
    uint32_t size = (uint32_t)ctx->r6;
    if (size != 0) {
        ReadQueue& q = acquire(rdram);
        Release release{ q };
        do_dma(rdram, q.mq, dest, physical, size, 0);
        osRecvMesg(rdram, q.mq, NULLPTR, OS_MESG_BLOCK);
        release.received = true;
    }
    // As the original does, for threads of the same priority.
    re2_osYieldThread(rdram, ctx);
}
