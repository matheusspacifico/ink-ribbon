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
std::atomic<uint64_t> events_posted{ 0 };
std::atomic<uint64_t> buffers_received{ 0 };
std::atomic<uint32_t> last_buffer_ms{ 0 };

void pacer(size_t (*frames_remaining)()) {
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        uint32_t mq = ai_queue.load();
        if (mq == 0) {
            continue;
        }
        uint64_t posted = events_posted.load();
        uint64_t received = buffers_received.load();
        // Events the game has not answered with a buffer yet.
        uint64_t outstanding = posted > received ? posted - received : 0;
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
        uint64_t target = game_rate.load() / 20;
        uint64_t waiting = frames_remaining() + outstanding * buffer_frames.load();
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
    std::thread{ pacer, frames_remaining }.detach();
}

void re2::audio_set_rate(uint32_t rate) {
    game_rate.store(rate);
}

void re2::audio_buffer_received(size_t frames) {
    buffer_frames.store((uint32_t)frames);
    last_buffer_ms.store(re2::now_ms());
    // The driver queues one buffer before it waits for its first event.
    if (buffers_received.load() < events_posted.load()) {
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
