// The 3DS entry point: describes the game to rt64-3ds's platform layer
// (recomp3ds::run), which sets up the console, the ROM stream, audio, input
// and threads and runs the runtime. Design: docs/ARCHITECTURE.md, "The 3DS
// port".
//
// Files in sdmc:/3ds/ink-ribbon/:
//   re2.n64.us.1.1.z64   the ROM (any file name works the first time: the
//                        platform finds it by hash and renames it)
//   log.txt              this run's log; log.prev.txt is the run before
//   status.txt           what the game is doing, once a second at first
//                        (status_3ds.cpp); also on the touch screen
//   settings.ini         the touch-screen menu's settings
//   NULLGFX.TXT          if present, display lists are accepted and not
//                        drawn: tells CPU problems from renderer problems
//   RECOMPRSP.TXT        if present, movies, pictures and sound use the
//                        recompiled RSP microcode instead of the native
//                        versions (slow)
#include <cinttypes>
#include <cstdio>
#include <string>
#include <unistd.h>

#include <3ds.h>

#include "recomp3ds.h"
#include "recomp3ds_internal.h"
#include "ultramodern/ultramodern.hpp"

#include "re2.hpp"
#include "re2_render.hpp"
#include "status_3ds.hpp"

extern "C" void recomp_entrypoint(uint8_t* rdram, recomp_context* ctx);
gpr get_entrypoint_address();

bool re2::verbose = true;       // the first runs of each microcode, overlay changes
bool re2::trace_sched = false;

// Milliseconds, without the 64-bit division svcGetSystemTick would need:
// the tick runs at 268111856 Hz, so a 1024th of it is 261828 a second.
// Wraps after four and a half hours; callers only compare close times.
uint32_t re2::now_ms() {
    return (uint32_t)(svcGetSystemTick() >> 10) / 262u;
}

// A 256th of the system tick runs at 1047312 Hz: a microsecond less 1/22.
uint32_t re2::timer_start() { return (uint32_t)(svcGetSystemTick() >> 8); }

uint32_t re2::timer_elapsed_us(uint32_t start) {
    uint32_t t = timer_start() - start;
    return t - t / 22;
}

namespace {

// XXH3-64 of the 64 MiB big-endian cartridge image, as in src/main/host.cpp.
constexpr uint64_t ROM_HASH = 0xFBD4B3F091ADEBEEULL;

// A page of the RDRAM model between the game's 4 MiB and the runtime's heap
// (CMakeLists.txt, RT64_3DS_HEAP_START) for data the host gives the runtime.
constexpr uint32_t HOST_PAGE = 0x80400000U;

// The VI mode libultra's VI manager starts with, near enough: 320x240, 16
// bit, NTSC. The game sets its own before it shows anything.
void set_default_vi_mode(uint8_t* rdram) {
    PTR(OSViMode) mode_ = (PTR(OSViMode))(int32_t)HOST_PAGE;
    OSViMode* mode = TO_PTR(OSViMode, mode_);
    *mode = OSViMode{};
    mode->type = 2;
    mode->comRegs.ctrl = 0x0000311E;
    mode->comRegs.width = 320;
    mode->comRegs.burst = 0x03E52239;
    mode->comRegs.vSync = 0x20D;
    mode->comRegs.hSync = 0xC15;
    mode->comRegs.leap = 0x0C150C15;
    mode->comRegs.hStart = 0x006C02EC;
    mode->comRegs.xScale = 0x200;
    for (OSViFieldRegs& field : mode->fldRegs) {
        field.origin = 640;
        field.yScale = 0x400;
        field.vStart = 0x002501FF;
        field.vBurst = 0x000E0204;
        field.vIntr = 2;
    }
    osViSetMode(PASS_RDRAM mode_);
}

// Runs on the game's start thread, after the runtime is up and just before
// the game's entry point.
void on_init(uint8_t* rdram, recomp_context*) {
    constexpr int32_t osMemSize = (int32_t)0x80000318;
    MEM_W(0, osMemSize) = 4 * 1024 * 1024;
    // The game calls osViSetSpecialFeatures before osViSetMode, which
    // libultra allows and the runtime does not (docs/RECOMP_DESIGN.md,
    // section 6). The PC host waits for the runtime's dummy mode; here the
    // game is already marked as started when the runtime comes up and that
    // mode is never set.
    set_default_vi_mode(rdram);
    re2::start_audio_pacer(recomp3ds::audio_frames_remaining);
    fprintf(stderr, "[host] entering the game with 4 MiB of RDRAM\n");
    status::note("entering the game");
    status::game_started(rdram);
}

void on_thread_created(uint8_t* rdram, recomp_context* ctx) {
    OSThread* t = TO_PTR(OSThread, ultramodern::this_thread());
    fprintf(stderr, "[thread] game thread %d starting: priority %d, argument 0x%08" PRIX32 ", stack 0x%08" PRIX32 "\n",
            (int)t->id, (int)t->priority, (uint32_t)ctx->r4, (uint32_t)ctx->r29);
    status::note("game thread %d starts, priority %d", (int)t->id, (int)t->priority);
}

// Names for the platform's per-thread load report (docs/ROM_NOTES.md,
// "Threads").
std::string game_thread_name(const OSThread* t) {
    switch (t->id) {
        case 0: return "[Game] MUSYX";
        case 1: return "[Game] SCHED";
        case 2: return "[Game] MAIN";
        case 7: return "[Game] IDLE";
        default: return "[Game] " + std::to_string((int)t->id);
    }
}

// Provisional: the real mapping is Phase 4.
const recomp3ds::ButtonMap BUTTONS[] = {
    { KEY_A, recomp3ds::N64_A }, { KEY_B, recomp3ds::N64_B },
    { KEY_L, recomp3ds::N64_Z }, { KEY_R, recomp3ds::N64_R },
    { KEY_START, recomp3ds::N64_START }, { KEY_SELECT, recomp3ds::N64_L },
    { KEY_X, recomp3ds::N64_CUP }, { KEY_Y, recomp3ds::N64_CDOWN },
    { KEY_DUP, recomp3ds::N64_DUP }, { KEY_DDOWN, recomp3ds::N64_DDOWN },
    { KEY_DLEFT, recomp3ds::N64_DLEFT }, { KEY_DRIGHT, recomp3ds::N64_DRIGHT },
};

const rt64_3ds::RenderDesc::FrameSize FRAME_SIZES[] = {
    { re2::FRAME_SIZES[0].w, re2::FRAME_SIZES[0].h },
    { re2::FRAME_SIZES[1].w, re2::FRAME_SIZES[1].h },
    { re2::FRAME_SIZES[2].w, re2::FRAME_SIZES[2].h },
};
static_assert(sizeof(FRAME_SIZES) == sizeof(re2::FRAME_SIZES));

// Log everything while the port is being brought up; settings.ini overrides.
const recomp3ds::MenuDefault MENU_DEFAULTS[] = { { "log_level", 2 } };

} // namespace

// Linker wraps (CMakeLists.txt): the audio pacer has to know the output rate
// and when the game has answered an audio event with a buffer.
extern "C" void __real_osAiSetNextBuffer_recomp(uint8_t* rdram, recomp_context* ctx);
extern "C" void __wrap_osAiSetNextBuffer_recomp(uint8_t* rdram, recomp_context* ctx) {
    uint32_t bytes = (uint32_t)ctx->r5;
    status::audio_buffer(TO_PTR(int16_t, (int32_t)ctx->r4), bytes / 2);
    __real_osAiSetNextBuffer_recomp(rdram, ctx);
    re2::audio_buffer_received(bytes / 4);
}
extern "C" void __real_osAiSetFrequency_recomp(uint8_t* rdram, recomp_context* ctx);
extern "C" void __wrap_osAiSetFrequency_recomp(uint8_t* rdram, recomp_context* ctx) {
    re2::audio_set_rate((uint32_t)ctx->r4);
    __real_osAiSetFrequency_recomp(rdram, ctx);
}

int main() {
    // Sent with 3dslink, the platform would leave stdout and stderr to
    // 3dslink's network console and log.txt would stay empty; and on an Old
    // 3DS it switches the wireless off right after. Always log to the card.
    __3dslink_host.s_addr = 0;
    status::start();
    status::note("ink-ribbon %s", INK_RIBBON_BUILD_ID);
    remove("sdmc:/3ds/ink-ribbon/log.prev.txt");
    rename("sdmc:/3ds/ink-ribbon/log.txt", "sdmc:/3ds/ink-ribbon/log.prev.txt");

    recomp3ds::GameDesc desc{};
    desc.game_id = u8"re2.n64.us.1.1";
    desc.sd_dir = "ink-ribbon";
    desc.rom_code = "NREE";
    desc.rom_version = 1;
    desc.rom_hint = "Needs the N64 game's USA Rev 1 cartridge image (64 MB, .z64).";
    desc.mods_folder = false;

    desc.entry = recomp::GameEntry{};
    desc.entry.rom_hash = ROM_HASH;
    desc.entry.internal_name = "Resident Evil II";
    desc.entry.display_name = "Resident Evil 2";
    desc.entry.game_id = desc.game_id;
    desc.entry.save_type = recomp::SaveType::AllowAll;
    desc.entry.is_enabled = true;
    desc.entry.entrypoint_address = get_entrypoint_address();
    desc.entry.entrypoint = recomp_entrypoint;
    desc.entry.thread_create_callback = on_thread_created;
    desc.entry.on_init_callback = on_init;
    desc.project_version = recomp::Version{ 0, 0, 1 };

    desc.rsp.get_rsp_microcode = re2::get_rsp_microcode;
    // The platform's last call here before it hashes the ROM.
    desc.register_overlays = [] {
        re2::register_overlays();
        status::note("checking the ROM's hash");
    };
    desc.get_game_thread_name = game_thread_name;

    // 64 MiB never fits beside the rest, on any console.
    desc.rom_old3ds = recomp3ds::GameDesc::RomPlace::Stream;
    desc.rom_new3ds = recomp3ds::GameDesc::RomPlace::Stream;

    // audio.cpp paces the game from the queue's real length, and movie and
    // audio tasks must have run when they report completion.
    desc.audio_margin_frames = 0;
    desc.audio_async = false;

    desc.button_map = BUTTONS;
    desc.button_map_count = sizeof(BUTTONS) / sizeof(BUTTONS[0]);
    desc.menu_defaults = MENU_DEFAULTS;
    desc.menu_default_count = sizeof(MENU_DEFAULTS) / sizeof(MENU_DEFAULTS[0]);

    desc.render.game_name = "ink-ribbon " INK_RIBBON_BUILD_ID;
    desc.render.ends_frame = [](const OSTask& task) { return (uint32_t)task.t.ucode == re2::FRAME_END_UCODE; };
    desc.render.frame_sizes = FRAME_SIZES;
    desc.render.frame_size_count = sizeof(FRAME_SIZES) / sizeof(FRAME_SIZES[0]);
    desc.render.frame_size_from_image = true;
    desc.render.display_aspect = re2::DISPLAY_ASPECT;
    desc.render.clip_to_frame = true;
    desc.null_renderer = access("sdmc:/3ds/ink-ribbon/NULLGFX.TXT", F_OK) == 0;

    re2::use_recompiled_rsp = access("sdmc:/3ds/ink-ribbon/RECOMPRSP.TXT", F_OK) == 0;
    status::note("RSP tasks: %s", re2::use_recompiled_rsp ? "recompiled microcode" : "native");

    status::note("starting the platform, %s renderer", desc.null_renderer ? "null" : "real");
    return recomp3ds::run(desc);
}
