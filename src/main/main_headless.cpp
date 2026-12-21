// Headless host: runs the recompiled game on the stock runtime with a
// renderer, audio output and controller that do nothing. It exists to prove
// the recompilation (boot, loading main, overlay mapping, threads) and to
// show how far the game runs before video and audio are connected.
//
//   ink-ribbon-headless <rom.z64> [--seconds N] [--mem 4|8] [--verbose]
//                       [--trace-sched]
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <thread>

#include "recomp.h"
#include "librecomp/game.hpp"
#include "librecomp/overlays.hpp"
#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"

#include "re2.hpp"

extern "C" void recomp_entrypoint(uint8_t* rdram, recomp_context* ctx);
gpr get_entrypoint_address();

bool re2::verbose = false;
bool re2::trace_sched = false;

uint32_t re2::now_ms() {
    static const auto start = std::chrono::steady_clock::now();
    return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
}

namespace {

// XXH3-64 of the 64 MiB big-endian cartridge image (the file whose SHA-1 is
// 62ec19bead748c12d38f6c5a7ab0831edbd3d44b).
constexpr uint64_t ROM_HASH = 0xFBD4B3F091ADEBEEULL;
const std::u8string GAME_ID = u8"re2.n64.us.1.1";

std::atomic<uint64_t> display_lists{ 0 };
std::atomic<uint64_t> screen_updates{ 0 };
std::atomic<uint64_t> vi_count{ 0 };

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
        uint64_t n = ++display_lists;
        if (n <= 3 || re2::verbose) {
            printf("[gfx] display list %" PRIu64 ": microcode 0x%08" PRIX32 ", data 0x%08" PRIX32
                   ", flags 0x%" PRIX32 "\n", n, task->t.ucode, task->t.data_ptr, task->t.flags);
            fflush(stdout);
        }
    }
    void send_dummy_workload(uint32_t) override {}
    void update_screen() override { ++screen_updates; }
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
    *buttons = 0;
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

void vi_callback() { ++vi_count; }

void message_box(const char* msg) {
    fprintf(stderr, "[runtime] %s\n", msg);
    re2::print_trace();
}

void thread_create_callback(uint8_t* rdram, recomp_context* ctx) {
    OSThread* t = TO_PTR(OSThread, ultramodern::this_thread());
    re2::set_trace_thread((int)t->id);
    printf("[thread] game thread %d starting: priority %d, argument 0x%08" PRIX32
           ", stack 0x%08" PRIX32 "\n", (int)t->id, (int)t->priority,
           (uint32_t)ctx->r4, (uint32_t)ctx->r29);
    fflush(stdout);
}

// RDRAM size reported to the game, in MiB. The game's first thread reads
// osMemSize and picks 320x240 with buffers below 4 MiB, or 640x480 with
// buffers above it when an Expansion Pak is present (docs/ROM_NOTES.md).
// The default is the 4 MiB configuration because that is the one the Old
// 3DS will run.
int mem_mib = 4;

void on_init(uint8_t* rdram, recomp_context*) {
    constexpr int32_t osMemSize = (int32_t)0x80000318;
    MEM_W(0, osMemSize) = mem_mib * 1024 * 1024;
    printf("[host] reporting %d MiB of RDRAM to the game\n", mem_mib);
}

void watchdog(int seconds) {
    for (int i = 1; i <= seconds; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (re2::verbose || i == seconds) {
            printf("[host] %d s: %" PRIu64 " VI, %" PRIu64 " display lists, %" PRIu64
                   " screen updates\n", i, vi_count.load(), display_lists.load(),
                   screen_updates.load());
            fflush(stdout);
        }
    }
    printf("[host] time limit reached\n");
    fflush(stdout);
    re2::print_rsp_counts();
    re2::print_trace();
    re2::print_thread_stacks();
    fflush(nullptr);
    std::_Exit(0);
}

} // namespace

int main(int argc, char** argv) {
    const char* rom_path = nullptr;
    int seconds = 10;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--verbose") == 0) {
            re2::verbose = true;
        }
        else if (strcmp(argv[i], "--trace-sched") == 0) {
            re2::trace_sched = true;
        }
        else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            seconds = atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--mem") == 0 && i + 1 < argc) {
            mem_mib = atoi(argv[++i]) == 8 ? 8 : 4;
        }
        else {
            rom_path = argv[i];
        }
    }
    if (rom_path == nullptr) {
        fprintf(stderr, "usage: %s <rom.z64> [--seconds N] [--mem 4|8] [--verbose] [--trace-sched]\n", argv[0]);
        return 2;
    }

    re2::install_crash_report();
    re2::now_ms();

    // The runtime keeps its own copy of the ROM here, next to the saves.
    std::filesystem::path config_path = std::filesystem::current_path() / "build" / "pc" / "userdata";
    std::filesystem::create_directories(config_path);
    recomp::register_config_path(config_path);

    recomp::GameEntry game{};
    game.rom_hash = ROM_HASH;
    game.internal_name = "RESIDENT EVIL II";
    game.display_name = "Resident Evil 2";
    game.game_id = GAME_ID;
    game.save_type = recomp::SaveType::AllowAll;
    game.is_enabled = true;
    game.entrypoint_address = get_entrypoint_address();
    game.entrypoint = recomp_entrypoint;
    game.thread_create_callback = thread_create_callback;
    game.on_init_callback = on_init;
    recomp::register_game(game);

    re2::register_overlays();

    recomp::RomValidationError rom_result = recomp::select_rom(rom_path, GAME_ID);
    if (rom_result != recomp::RomValidationError::Good) {
        fprintf(stderr, "ROM rejected (error %d): %s\n", (int)rom_result, rom_path);
        return 1;
    }

    std::thread{ watchdog, seconds }.detach();

    recomp::Configuration cfg{};
    cfg.project_version = recomp::Version{ 0, 0, 1 };
    cfg.rsp_callbacks = { .get_rsp_microcode = re2::get_rsp_microcode };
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
    cfg.events_callbacks = { .vi_callback = vi_callback, .gfx_init_callback = nullptr };
    cfg.error_handling_callbacks = { .message_box = message_box };
    cfg.threads_callbacks = { .get_game_thread_name = nullptr };

    // recomp::start blocks; the game is started from another thread once
    // the runtime is up.
    std::thread{ [] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        recomp::start_game(GAME_ID, "");
    } }.detach();
    recomp::start(cfg);
    return 0;
}
