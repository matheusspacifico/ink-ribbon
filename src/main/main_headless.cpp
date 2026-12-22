// Headless host: runs the recompiled game on the stock runtime with a
// renderer, audio output and controller that do nothing. It exists to prove
// the recompilation (boot, loading main, overlay mapping, threads, RSP
// microcode) without a window or a GPU, and to show what the game does.
//
//   ink-ribbon-headless <rom.z64> [--seconds N] [--mem 4|8] [--verbose]
//                       [--trace-sched] [--press SCRIPT]
//
// --press feeds controller input from a script; see host.hpp.
//
// RE2_CAPTURE and RE2_LIST_CHECK look at the display lists; see list_tools.hpp.
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"

#include "host.hpp"
#include "list_tools.hpp"
#include "re2.hpp"

namespace {

class NullRenderer final : public ultramodern::renderer::RendererContext {
public:
    explicit NullRenderer(uint8_t* rdram) : capture(rdram), check(rdram) {
        setup_result = ultramodern::renderer::SetupResult::Success;
        chosen_api = ultramodern::renderer::GraphicsApi::Auto;
    }
    bool valid() override { return true; }
    bool update_config(const ultramodern::renderer::GraphicsConfig&,
                       const ultramodern::renderer::GraphicsConfig&) override { return true; }
    void enable_instant_present() override {}
    void send_dl(const OSTask* task) override {
        static uint64_t n = 0;
        host::count_display_list();
        capture.list(task);
        check.list(task);
        if (++n <= 3 || re2::verbose) {
            printf("[gfx] display list %" PRIu64 ": microcode 0x%08" PRIX32 ", data 0x%08" PRIX32
                   ", flags 0x%" PRIX32 "\n", n, task->t.ucode, task->t.data_ptr, task->t.flags);
            fflush(stdout);
        }
    }
    void send_dummy_workload(uint32_t) override {}
    void update_screen() override {
        host::count_screen_update();
        capture.screen();
    }
    void shutdown() override {}
    uint32_t get_display_framerate() const override { return 60; }
    float get_resolution_scale() const override { return 1.0f; }
private:
    ListCapture capture;
    ListCheck check;
};

std::unique_ptr<ultramodern::renderer::RendererContext> create_render_context(
        uint8_t* rdram, ultramodern::renderer::WindowHandle, bool) {
    return std::make_unique<NullRenderer>(rdram);
}

// The runtime wants a window handle that is not null; nothing reads it here.
int dummy_window;
ultramodern::renderer::WindowHandle create_window(ultramodern::gfx_callbacks_t::gfx_data_t) {
    return reinterpret_cast<ultramodern::renderer::WindowHandle>(&dummy_window);
}

// There is no audio device; a clock plays the part of one, so that the
// game is asked for audio at the rate a device would consume it.
std::mutex audio_mutex;
uint32_t audio_rate = 22050;
double audio_frames_waiting = 0.0;
uint32_t audio_last_ms = 0;
std::atomic<uint64_t> audio_buffers{ 0 };
// How often and for how long that device ran out of audio, once it had some.
uint32_t audio_underruns = 0;
double audio_dry_ms = 0.0;
bool audio_dry = false;
// The loudest sample so far, and when the first one that is not 0 came.
std::atomic<int> audio_peak{ 0 };
std::atomic<uint32_t> audio_first_sound_ms{ 0 };

void audio_consume() { // audio_mutex held
    uint32_t now = re2::now_ms();
    audio_frames_waiting -= (now - audio_last_ms) * (audio_rate / 1000.0);
    if (audio_frames_waiting < 0.0) {
        if (audio_buffers != 0) {
            audio_dry_ms -= audio_frames_waiting / (audio_rate / 1000.0);
            if (!audio_dry) {
                audio_underruns++;
                if (re2::verbose) {
                    printf("[%" PRIu32 " ms] [audio] ran dry\n", now);
                }
            }
            audio_dry = true;
        }
        audio_frames_waiting = 0.0;
    }
    audio_last_ms = now;
}
void queue_samples(int16_t* samples, size_t sample_count) {
    for (size_t i = 0; i < sample_count; i++) {
        int level = std::abs((int)samples[i]);
        if (level > audio_peak) {
            if (audio_peak == 0) {
                audio_first_sound_ms = re2::now_ms();
            }
            audio_peak = level;
        }
    }
    re2::audio_buffer_received(sample_count / 2);
    ++audio_buffers;
    std::lock_guard lock{ audio_mutex };
    audio_consume();
    audio_frames_waiting += sample_count / 2;
    audio_dry = false;
}
size_t get_frames_remaining() {
    std::lock_guard lock{ audio_mutex };
    audio_consume();
    return (size_t)audio_frames_waiting;
}
void set_frequency(uint32_t freq) {
    printf("[audio] output frequency %" PRIu32 " Hz\n", freq);
    std::lock_guard lock{ audio_mutex };
    audio_rate = freq;
    re2::audio_set_rate(freq);
}
void audio_report() {
    printf("[audio] %" PRIu64 " buffers queued by the game, peak %d, first sound at %" PRIu32 " ms\n",
           audio_buffers.load(), audio_peak.load(), audio_first_sound_ms.load());
    std::lock_guard lock{ audio_mutex };
    printf("[audio] ran dry %" PRIu32 " times, %.0f ms in all\n", audio_underruns, audio_dry_ms);
}

void final_report() {
    audio_report();
    ListCheck::report();
}

void poll_input() {}
bool get_input(int, uint16_t* buttons, float* x, float* y) {
    *buttons = host::scripted_buttons();
    *x = 0.0f;
    *y = 0.0f;
    return true;
}
void set_rumble(int, bool) {}
ultramodern::input::connected_device_info_t get_connected_device_info(int controller_num) {
    if (controller_num == 0) {
        return { ultramodern::input::Device::Controller, ultramodern::input::Pak::None };
    }
    return { ultramodern::input::Device::None, ultramodern::input::Pak::None };
}

} // namespace

int main(int argc, char** argv) {
    host::Options options;
    options.seconds = 10;
    if (!host::parse_args(argc, argv, options)) {
        return 2;
    }
    if (!host::register_game(options)) {
        return 1;
    }
    host::start_watchdog(options, final_report);

    recomp::Configuration cfg = host::base_configuration();
    cfg.renderer_callbacks = { .create_render_context = create_render_context };
    cfg.audio_callbacks = {
        .queue_samples = queue_samples,
        .get_frames_remaining = get_frames_remaining,
        .set_frequency = set_frequency,
    };
    cfg.input_callbacks = {
        .poll_input = poll_input,
        .get_input = get_input,
        .set_rumble = set_rumble,
        .get_connected_device_info = get_connected_device_info,
    };
    cfg.gfx_callbacks = { .create_gfx = nullptr, .create_window = create_window, .update_gfx = nullptr };

    re2::start_audio_pacer(get_frames_remaining);
    host::start_game_when_ready();
    recomp::start(cfg);
    return 0;
}
