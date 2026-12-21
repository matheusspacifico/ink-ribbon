// Headless host: runs the recompiled game on the stock runtime with a
// renderer, audio output and controller that do nothing. It exists to prove
// the recompilation (boot, loading main, overlay mapping, threads, RSP
// microcode) without a window or a GPU, and to show what the game does.
//
//   ink-ribbon-headless <rom.z64> [--seconds N] [--mem 4|8] [--verbose]
//                       [--trace-sched] [--press SCRIPT]
//
// --press feeds controller input from a script; see host.hpp.
#include <cinttypes>
#include <cstdio>
#include <memory>

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"

#include "host.hpp"
#include "re2.hpp"

namespace {

class NullRenderer final : public ultramodern::renderer::RendererContext {
public:
    NullRenderer() {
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
        if (++n <= 3 || re2::verbose) {
            printf("[gfx] display list %" PRIu64 ": microcode 0x%08" PRIX32 ", data 0x%08" PRIX32
                   ", flags 0x%" PRIX32 "\n", n, task->t.ucode, task->t.data_ptr, task->t.flags);
            fflush(stdout);
        }
    }
    void send_dummy_workload(uint32_t) override {}
    void update_screen() override { host::count_screen_update(); }
    void shutdown() override {}
    uint32_t get_display_framerate() const override { return 60; }
    float get_resolution_scale() const override { return 1.0f; }
};

std::unique_ptr<ultramodern::renderer::RendererContext> create_render_context(
        uint8_t*, ultramodern::renderer::WindowHandle, bool) {
    return std::make_unique<NullRenderer>();
}

// The runtime wants a window handle that is not null; nothing reads it here.
int dummy_window;
ultramodern::renderer::WindowHandle create_window(ultramodern::gfx_callbacks_t::gfx_data_t) {
    return reinterpret_cast<ultramodern::renderer::WindowHandle>(&dummy_window);
}

void queue_samples(int16_t*, size_t) {}
size_t get_frames_remaining() { return 0; }
void set_frequency(uint32_t freq) {
    printf("[audio] output frequency %" PRIu32 " Hz\n", freq);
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
    host::start_watchdog(options, nullptr);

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

    host::start_game_when_ready();
    recomp::start(cfg);
    return 0;
}
