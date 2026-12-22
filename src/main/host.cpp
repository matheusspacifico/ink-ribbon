#include "host.hpp"

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "recomp.h"
#include "librecomp/overlays.hpp"
#include "ultramodern/ultramodern.hpp"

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

uint32_t re2::timer_start() {
    return (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

uint32_t re2::timer_elapsed_us(uint32_t start) { return timer_start() - start; }

namespace {

// XXH3-64 of the 64 MiB big-endian cartridge image (the file whose SHA-1 is
// 62ec19bead748c12d38f6c5a7ab0831edbd3d44b).
constexpr uint64_t ROM_HASH = 0xFBD4B3F091ADEBEEULL;
const std::u8string GAME_ID = u8"re2.n64.us.1.1";

std::atomic<uint64_t> display_lists{ 0 };
std::atomic<uint64_t> screen_updates{ 0 };
std::atomic<uint64_t> vi_count{ 0 };

void vi_callback() { ++vi_count; }

struct Press {
    uint64_t first_vi;
    uint64_t last_vi;
    uint16_t buttons;
};
std::vector<Press> presses;

uint16_t button_by_name(const std::string& name) {
    static const struct { const char* name; uint16_t bit; } table[] = {
        { "a", 0x8000 }, { "b", 0x4000 }, { "z", 0x2000 }, { "start", 0x1000 },
        { "up", 0x0800 }, { "down", 0x0400 }, { "left", 0x0200 }, { "right", 0x0100 },
        { "l", 0x0020 }, { "r", 0x0010 },
        { "cup", 0x0008 }, { "cdown", 0x0004 }, { "cleft", 0x0002 }, { "cright", 0x0001 },
    };
    for (const auto& entry : table) {
        if (name == entry.name) {
            return entry.bit;
        }
    }
    fprintf(stderr, "--press: unknown button \"%s\"\n", name.c_str());
    std::exit(2);
}

void parse_presses(const std::string& script) {
    size_t pos = 0;
    while (pos < script.size()) {
        size_t end = script.find(',', pos);
        if (end == std::string::npos) {
            end = script.size();
        }
        std::string item = script.substr(pos, end - pos);
        pos = end + 1;
        size_t c1 = item.find(':');
        if (c1 == std::string::npos) {
            fprintf(stderr, "--press: expected TIME:BUTTON in \"%s\"\n", item.c_str());
            std::exit(2);
        }
        size_t c2 = item.find(':', c1 + 1);
        double seconds = atof(item.substr(0, c1).c_str());
        std::string names = item.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
        uint64_t frames = c2 == std::string::npos ? 6 : strtoull(item.c_str() + c2 + 1, nullptr, 10);
        Press press{};
        press.first_vi = (uint64_t)(seconds * 60.0);
        press.last_vi = press.first_vi + (frames > 0 ? frames - 1 : 0);
        size_t n = 0;
        while (n <= names.size()) {
            size_t plus = names.find('+', n);
            if (plus == std::string::npos) {
                plus = names.size();
            }
            press.buttons |= button_by_name(names.substr(n, plus - n));
            n = plus + 1;
        }
        presses.push_back(press);
    }
}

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

// The game's first thread reads osMemSize and picks 320x240 with buffers
// below 4 MiB, or 640x480 with buffers above it when an Expansion Pak is
// present (docs/ROM_NOTES.md). The default is the 4 MiB configuration
// because that is the one the Old 3DS will run.
int mem_mib = 4;

void on_init(uint8_t* rdram, recomp_context*) {
    constexpr int32_t osMemSize = (int32_t)0x80000318;
    MEM_W(0, osMemSize) = mem_mib * 1024 * 1024;
    printf("[host] reporting %d MiB of RDRAM to the game\n", mem_mib);
}

void watchdog(int seconds, void (*extra_report)()) {
    for (int i = 1; seconds == 0 || i <= seconds; i++) {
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
    if (extra_report != nullptr) {
        extra_report();
    }
    host::print_rom_stream_report();
    re2::print_rsp_counts();
    re2::print_rsp_check();
    re2::print_trace();
    re2::print_thread_stacks();
    fflush(nullptr);
    std::_Exit(0);
}

} // namespace

bool host::parse_args(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--verbose") == 0) {
            re2::verbose = true;
        }
        else if (strcmp(argv[i], "--trace-sched") == 0) {
            re2::trace_sched = true;
        }
        else if (strcmp(argv[i], "--stream") == 0) {
            options.stream = true;
        }
        else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            options.seconds = atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--press") == 0 && i + 1 < argc) {
            parse_presses(argv[++i]);
        }
        else if (strcmp(argv[i], "--mem") == 0 && i + 1 < argc) {
            options.mem_mib = atoi(argv[++i]) == 8 ? 8 : 4;
        }
        else {
            options.rom_path = argv[i];
        }
    }
    if (options.rom_path == nullptr) {
        fprintf(stderr, "usage: %s <rom.z64> [--seconds N] [--mem 4|8] [--verbose] [--trace-sched]\n"
                "       [--stream]\n"
                "       [--press TIME:BUTTON[+BUTTON][:FRAMES],...]\n", argv[0]);
        return false;
    }
    return true;
}

bool host::register_game(const Options& options) {
    mem_mib = options.mem_mib;
    re2::install_crash_report();
    re2::now_ms();

    // The runtime keeps its own copy of the ROM here, next to the saves.
    std::filesystem::path config_path = std::filesystem::current_path() / "build" / "pc" / "userdata";
    std::filesystem::create_directories(config_path);
    recomp::register_config_path(config_path);

    recomp::GameEntry game{};
    game.rom_hash = ROM_HASH;
    game.internal_name = "Resident Evil II";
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

    // docs/TOOLCHAIN.md, "Desktop build".
    const char* rsp = getenv("RE2_RSP");
    re2::use_recompiled_rsp = rsp != nullptr && strcmp(rsp, "recompiled") == 0;
    if (getenv("RE2_RSP_CHECK") != nullptr) {
        re2::rsp_check = re2::check_rsp_task;
    }

    if (options.stream) {
        use_rom_stream();
    }
    recomp::RomValidationError rom_result = recomp::select_rom(options.rom_path, GAME_ID);
    if (rom_result != recomp::RomValidationError::Good) {
        fprintf(stderr, "ROM rejected (error %d): %s\n", (int)rom_result, options.rom_path);
        return false;
    }
    return true;
}

recomp::Configuration host::base_configuration() {
    recomp::Configuration cfg{};
    cfg.project_version = recomp::Version{ 0, 0, 1 };
    cfg.rsp_callbacks = { .get_rsp_microcode = re2::get_rsp_microcode };
    cfg.events_callbacks = { .vi_callback = vi_callback, .gfx_init_callback = nullptr };
    cfg.error_handling_callbacks = { .message_box = message_box };
    cfg.threads_callbacks = { .get_game_thread_name = nullptr };
    return cfg;
}

void host::start_watchdog(const Options& options, void (*extra_report)()) {
    if (options.seconds == 0 && !re2::verbose) {
        return;
    }
    std::thread{ watchdog, options.seconds, extra_report }.detach();
}

uint16_t host::scripted_buttons() {
    uint64_t now = vi_count.load();
    uint16_t buttons = 0;
    for (const Press& press : presses) {
        if (now >= press.first_vi && now <= press.last_vi) {
            buttons |= press.buttons;
        }
    }
    return buttons;
}

void host::count_display_list() { ++display_lists; }
double host::game_seconds() { return vi_count.load() / 60.0; }
void host::count_screen_update() { ++screen_updates; }

void host::start_game_when_ready() {
    std::thread{ [] {
        // The game calls osViSetSpecialFeatures before osViSetMode. libultra
        // allows that (its VI manager starts with a default mode); the
        // runtime's version dereferences a mode pointer that is null until
        // either osViSetMode or its own VI thread, which installs a dummy
        // mode on every retrace while no game is running, has set it. So
        // wait for that thread to have run twice (once per VI state) before
        // starting the game. A slow renderer start-up otherwise loses the
        // race and the game crashes in its first VI call.
        do {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        } while (vi_count.load() < 2);
        recomp::start_game(GAME_ID, "");
    } }.detach();
}
