// The audio interrupt (OS_EVENT_AI), paced by the host's audio output.
//
// MusyX's driver thread (0x800A2560) gives the AI exactly one buffer of
// 0x300 bytes (192 stereo frames) per AI event and never calls
// osAiGetLength. On the console the event is the AI interrupt: it fires
// each time a buffer has finished playing, about 115 times a second at
// 22050 Hz. The runtime sends the event once per retrace instead, which
// suits games that size each buffer from osAiGetLength but gives this one
// about half the audio it has to produce: sound with a gap after every
// buffer.
//
// So the game's osSetEventMesg is ours (re2_osSetEventMesg): the AI
// registration is kept here and not passed on, and a host thread posts the
// event whenever the audio waiting to be played drops below a small
// target. Everything else is passed to the runtime unchanged.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <thread>
#ifdef __3DS__
#include "ultramodern/host_thread.hpp"
#endif

#include "recomp.h"
#include "ultramodern/ultramodern.hpp"

#include "re2.hpp"
#include "re2_host.h"

extern "C" void osSetEventMesg(RDRAM_ARG OSEvent event_id, PTR(OSMesgQueue) mq, OSMesg msg);

namespace {

std::atomic<uint32_t> ai_queue{ 0 };
std::atomic<uint32_t> ai_message{ 0 };

std::atomic<uint32_t> game_rate{ 22050 };
// Frames in the buffer the game queued most recently.
std::atomic<uint32_t> buffer_frames{ 192 };
// Only their signed difference matters, so they may wrap. It can be -1 for a
// moment: the pacer's reset below races with a buffer arriving.
std::atomic<uint32_t> events_posted{ 0 };
std::atomic<uint32_t> buffers_received{ 0 };
std::atomic<uint32_t> last_buffer_ms{ 0 };

// How often the pacer looks. One buffer lasts 8.7 ms; on the 3DS every
// wake-up costs the game's core a thread switch.
#ifdef __3DS__
constexpr int PACER_SLEEP_MS = 4;
#else
constexpr int PACER_SLEEP_MS = 1;
#endif

void pacer(size_t (*frames_remaining)()) {
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(PACER_SLEEP_MS));
        uint32_t mq = ai_queue.load();
        if (mq == 0) {
            continue;
        }
        uint32_t posted = events_posted.load();
        uint32_t received = buffers_received.load();
        // Events the game has not answered with a buffer yet.
        uint32_t outstanding = (uint32_t)std::max<int32_t>((int32_t)(posted - received), 0);
        if (outstanding != 0 && re2::now_ms() - last_buffer_ms.load() > 100) {
            // An event was lost (the game's queue was full, or it is not
            // listening right now). Start counting again.
            events_posted.store(received);
            outstanding = 0;
        }
        if (outstanding >= 2) {
            continue;
        }
        // Keep about 50 ms waiting: enough to ride out a late game thread
        // (they only switch inside runtime calls), short enough not to be
        // heard as delay.
        uint32_t target = game_rate.load() / 20;
        uint32_t waiting = (uint32_t)frames_remaining() + outstanding * buffer_frames.load();
        if (waiting < target) {
            events_posted.fetch_add(1);
            ultramodern::enqueue_external_message_src(
                (PTR(OSMesgQueue))(int32_t)mq, (OSMesg)ai_message.load(), false,
                ultramodern::EventMessageSource::Ai);
        }
    }
}

} // namespace

void re2::start_audio_pacer(size_t (*frames_remaining)()) {
#ifdef __3DS__
    // A thread with the runtime's timer thread's priority and core, above the
    // game's threads. Never joined: it runs until the process ends.
    static ultramodern::HostThread thread;
    thread = ultramodern::HostThread(ultramodern::HostThreadKind::Timer,
                                     [frames_remaining] { pacer(frames_remaining); });
    thread.detach();
#else
    std::thread{ pacer, frames_remaining }.detach();
#endif
}

void re2::audio_set_rate(uint32_t rate) {
    game_rate.store(rate);
}

void re2::audio_buffer_received(size_t frames) {
    buffer_frames.store((uint32_t)frames);
    last_buffer_ms.store(re2::now_ms());
    // The driver queues one buffer before it waits for its first event.
    if ((int32_t)(events_posted.load() - buffers_received.load()) > 0) {
        buffers_received.fetch_add(1);
    }
}

// libultra's osSetEventMesg(event, queue, message).
extern "C" void re2_osSetEventMesg(uint8_t* rdram, void* ctx_) {
    recomp_context* ctx = (recomp_context*)ctx_;
    OSEvent event = (OSEvent)ctx->r4;
    if (event == OS_EVENT_AI) {
        ai_message.store((uint32_t)ctx->r6);
        ai_queue.store((uint32_t)ctx->r5);
        if (re2::verbose) {
            printf("[audio] AI event registered on queue 0x%08" PRIX32 ", message 0x%" PRIX32 "\n",
                   (uint32_t)ctx->r5, (uint32_t)ctx->r6);
        }
        return;
    }
    osSetEventMesg(rdram, event, (PTR(OSMesgQueue))(int32_t)ctx->r5, (OSMesg)ctx->r6);
}
