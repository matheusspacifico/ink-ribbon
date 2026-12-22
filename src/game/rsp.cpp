// RSP tasks: which go to the renderer, which run recompiled microcode, which
// have a native version (rsp_native.cpp, musyx_native.cpp).
// The design and the reasons are in docs/RECOMP_DESIGN.md, section 5.
//
// The microcode functions come from generated/rsp/ (tools/recompile_rsp.sh).
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <thread>

#include "librecomp/addresses.hpp"
#include "librecomp/rsp.hpp"
#include "ultramodern/ultramodern.hpp"

#include "re2.hpp"
#include "re2_host.h"
#include "rsp_native.hpp"

bool re2::use_recompiled_rsp = false;
re2::RspCheck* re2::rsp_check = nullptr;

extern RspUcodeFunc rsp_musyx;
extern RspUcodeFunc rsp_fmv_resize;
extern RspUcodeFunc rsp_fmv_80184060;
extern RspUcodeFunc rsp_fmv_decode_frame;
extern RspUcodeFunc rsp_fmv_801847E0;
extern RspUcodeFunc rsp_fmv_fill_double_buffer;

namespace {

struct Microcode {
    uint32_t text;       // task.ucode as the game writes it
    uint32_t type;       // task.type as the game writes it
    RspUcodeFunc* func;
    const char* name;
    rsp_native::Func* native = nullptr; // used instead of func when it can
    // Which argument words hold the output's address, the distance between
    // its parts and their number, for hash_output. All 0 for MusyX, which
    // hashes its blocks itself (rsp_native::musyx_hashes).
    uint8_t out_arg = 0, step_arg = 0, count_arg = 0;
    std::atomic<uint64_t> runs{ 0 };
    // Written by the SP task thread only. The total wraps after 71 minutes
    // inside one microcode.
    std::atomic<uint32_t> finished{ 0 }, total_us{ 0 }, max_us{ 0 };
    // Runs the native version left to the microcode.
    std::atomic<uint32_t> not_native{ 0 };
};

Microcode microcodes[] = {
    { 0x800B2700, M_AUDTASK, rsp_musyx, "musyx", rsp_native::musyx },
    { 0x80031460, M_GFXTASK, rsp_fmv_resize, "resize", rsp_native::resize, 1, 6, 3 },
    { 0x80184060, M_GFXTASK, rsp_fmv_80184060, "fmv_80184060" },
    { 0x80184470, M_GFXTASK, rsp_fmv_decode_frame, "fmv_decode_frame", rsp_native::decode_frame,
      3, 9, 7 },
    { 0x801847E0, M_GFXTASK, rsp_fmv_801847E0, "fmv_801847E0" },
    { 0x80184970, M_GFXTASK, rsp_fmv_fill_double_buffer, "fmv_fill_double_buffer",
      rsp_native::fill_double_buffer, 1, 7, 4 },
};

Microcode* find_microcode(uint32_t text) {
    for (Microcode& m : microcodes) {
        if (m.text == text) {
            return &m;
        }
    }
    return nullptr;
}

constexpr uint32_t DMEM_TASK = 0xFC0; // where rspboot expects the OSTask

// The microcode the SP task thread is inside, for the stall report.
std::atomic<Microcode*> running{ nullptr };

// Only the SP task thread touches these.
Microcode* current = nullptr;
uint8_t dmem_after_last_task[0x1000];

// Diagnostic: RE2_DUMP_TASK=<run>:<directory> writes the memory that run
// number <run> of each movie task read and wrote to files in <directory>,
// for looking at a frame outside the game. The files are game data: keep
// them out of the repository.
const char* dump_dir = nullptr;
uint64_t dump_run = 0;

// Diagnostic: RE2_RSP_DELAY=<movie ms>[:<audio ms>] makes every movie/image
// task (and every audio task) take that much longer, to see on the PC what
// the game does on a host as slow as the Old 3DS. The wait comes before the
// microcode runs, so that a game that does not wait for the task and reuses
// its input shows up as a wrong picture.
int movie_delay_ms = 0;
int audio_delay_ms = 0;

// Diagnostic: RE2_MUSYX_HASHES=1 logs the hashes of every MusyX task instead
// of one in 64, to look up the ones in a console's log.
bool all_musyx_hashes = false;

void dump_range(uint8_t* rdram, const char* task, const char* what, uint32_t addr, uint32_t size) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s_%s_%06X.bin", dump_dir, task, what, (unsigned)(addr & 0xFFFFFF));
    FILE* f = fopen(path, "wb");
    if (f == nullptr) {
        return;
    }
    for (uint32_t i = 0; i < size; i++) {
        fputc((uint8_t)MEM_B(i, (int64_t)(int32_t)((addr & 0xFFFFFF) + 0x80000000U)), f);
    }
    fclose(f);
}

void dump_task(uint8_t* rdram, const char* name, const uint32_t* args) {
    printf("[rsp] dumping %s run %" PRIu64 ":", name, dump_run);
    for (int i = 0; i < 10; i++) {
        printf(" %08" PRIX32, args[i]);
    }
    printf("\n");
    // Generous fixed sizes around each address argument; the layout is
    // worked out from the files.
    for (int i = 0; i < 4; i++) {
        char what[8];
        snprintf(what, sizeof(what), "arg%d", i);
        dump_range(rdram, name, what, args[i], 0x40000);
    }
}

// FNV-1a over the words of a movie/image task's output. Logged for a few
// runs, so that a console's log can be compared with the PC's: a movie has
// the same frames on both.
uint32_t hash_output(uint8_t* rdram, const Microcode& m, const uint32_t* args) {
    uint32_t addr = args[m.out_arg] & 0xFFFFF8;
    uint32_t size = args[m.step_arg] * args[m.count_arg];
    if (addr >= 0x400000 || size > 0x400000 - addr) {
        return 0;
    }
    const uint32_t* p = reinterpret_cast<const uint32_t*>(rdram + addr);
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0; i < size / 4; i++) {
        hash = (hash ^ p[i]) * 16777619u;
    }
    return hash;
}

void log_musyx_hashes(uint64_t run, const rsp_native::MusyxHashes& hashes) {
    for (uint32_t i = 0; i < hashes.blocks; i++) {
        const auto& block = hashes.block[i];
        printf("[rsp] musyx run %" PRIu64 " block %" PRIu32 ": %" PRIu32 " voices, input %08" PRIX32
               ", output %08" PRIX32 "\n", run, i, block.voices, block.input, block.output);
    }
}

// What the SP task thread calls for every task we recognise. On entry
// librecomp has copied the task header to DMEM 0xFC0 and 0xF80 bytes from
// task.ucode_data to DMEM 0.
RspExitReason run_microcode(uint8_t* rdram, uint32_t ucode_addr) {
    OSTask* header = reinterpret_cast<OSTask*>(&dmem[DMEM_TASK]);
    header->t.type = current->type;

    // rspboot loads ucode_data_size bytes; the rest of DMEM is whatever the
    // previous task left. Both values are multiples of 4, so whole host
    // words are copied and DMEM's byte order within a word does not matter.
    uint32_t loaded = header->t.ucode_data_size & ~3U;
    if (loaded < DMEM_TASK) {
        memcpy(&dmem[loaded], &dmem_after_last_task[loaded], DMEM_TASK - loaded);
    }

    uint64_t n = ++current->runs;
    bool log = re2::verbose && (n <= 4 || (n & (n - 1)) == 0);
    if (log) {
        printf("[%6u ms] [rsp] %s run %" PRIu64 ": data 0x%08" PRIX32 " size 0x%" PRIX32
               ", data_ptr 0x%08" PRIX32 "\n", re2::now_ms(), current->name, n,
               (uint32_t)header->t.ucode_data, (uint32_t)header->t.ucode_data_size,
               (uint32_t)header->t.data_ptr);
        printf("[rsp]   data words:");
        for (uint32_t i = 0; i < 0x80 && i < loaded; i += 4) {
            printf(" %08" PRIX32, RSP_MEM_W_LOAD(i, 0));
        }
        printf("\n");
        fflush(stdout);
    }

    uint32_t args[10];
    for (uint32_t i = 0; i < 10; i++) {
        args[i] = RSP_MEM_W_LOAD(i * 4, 0);
    }

    if (re2::rsp_check != nullptr) {
        re2::rsp_check(rdram, ucode_addr, { current->name, current->func, current->native, loaded });
    }

    // One MusyX task in 64 is one every two seconds.
    static rsp_native::MusyxHashes hashes;
    bool is_musyx = current->native == rsp_native::musyx;
    bool hash_musyx = is_musyx && (log || all_musyx_hashes || (re2::verbose && n % 64 == 0));
    hashes.blocks = 0;
    rsp_native::musyx_hashes = hash_musyx ? &hashes : nullptr;

    running.store(current);
    uint32_t start = re2::timer_start();
    if (int delay = current->type == M_AUDTASK ? audio_delay_ms : movie_delay_ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
    }
    RspExitReason reason = RspExitReason::Broke;
    bool native = current->native != nullptr && !re2::use_recompiled_rsp;
    if (native && !current->native(rdram)) {
        native = false;
        if (current->not_native++ == 0) {
            fprintf(stderr, "[rsp] %s: arguments the native version does not handle; using the microcode\n",
                    current->name);
        }
    }
    if (!native) {
        reason = current->func(rdram, ucode_addr);
    }
    uint32_t us = re2::timer_elapsed_us(start);
    running.store(nullptr);
    current->total_us += us;
    if (us > current->max_us) {
        current->max_us = us;
    }
    ++current->finished;
    if (hash_musyx) {
        log_musyx_hashes(n, hashes);
        fflush(stdout);
    }
    if (log && current->native != nullptr && !is_musyx) {
        printf("[rsp] %s run %" PRIu64 " output hash %08" PRIX32 "\n", current->name, n,
               hash_output(rdram, *current, args));
        fflush(stdout);
    }

    if (dump_dir != nullptr && n == dump_run) {
        dump_task(rdram, current->name, args);
    }
    memcpy(dmem_after_last_task, dmem, sizeof(dmem_after_last_task));
    return reason;
}

} // namespace

RspUcodeFunc* re2::get_rsp_microcode(const OSTask* task) {
    static bool env_read = false;
    if (!env_read) {
        env_read = true;
        if (const char* env = getenv("RE2_DUMP_TASK")) {
            char* colon = nullptr;
            dump_run = strtoull(env, &colon, 10);
            if (colon != nullptr && *colon == ':') {
                dump_dir = colon + 1;
            }
        }
        if (const char* env = getenv("RE2_RSP_DELAY")) {
            sscanf(env, "%d:%d", &movie_delay_ms, &audio_delay_ms);
        }
        all_musyx_hashes = getenv("RE2_MUSYX_HASHES") != nullptr;
    }
    current = find_microcode(task->t.ucode);
    if (current == nullptr) {
        fprintf(stderr, "[rsp] no recompiled microcode for task type %" PRIu32
                " with text at 0x%08" PRIX32 "\n", task->t.type, task->t.ucode);
        return nullptr;
    }
    return run_microcode;
}

namespace {
std::atomic<uint32_t> display_lists{ 0 }, audio_tasks{ 0 }, movie_tasks{ 0 }, movie_waits{ 0 };
}

re2::TaskCounts re2::task_counts() {
    const Microcode* m = running.load();
    return { display_lists.load(), audio_tasks.load(), movie_tasks.load(), m != nullptr ? m->name : nullptr,
             movie_waits.load() };
}

size_t re2::microcode_times(MicrocodeTime* out, size_t max) {
    size_t n = 0;
    for (const Microcode& m : microcodes) {
        uint32_t runs = m.finished.load();
        if (runs != 0 && n < max) {
            out[n++] = { m.name, runs, m.total_us.load() / runs, m.max_us.load(), m.not_native.load() };
        }
    }
    return n;
}

void re2::print_rsp_counts() {
    for (const Microcode& m : microcodes) {
        uint32_t finished = m.finished.load();
        printf("[rsp] %-22s 0x%08" PRIX32 ": %" PRIu64 " runs, average %" PRIu32 " us, max %" PRIu32 " us\n",
               m.name, m.text, m.runs.load(), finished ? m.total_us.load() / finished : 0, m.max_us.load());
        if (m.native != nullptr) {
            printf("[rsp] %-22s %s, %" PRIu32 " runs left to the microcode\n", "",
                   re2::use_recompiled_rsp ? "native version switched off" : "native", m.not_native.load());
        }
    }
    printf("[rsp] the movie waited for a task on %" PRIu32 " retraces\n", movie_waits.load());
    if (const Microcode* m = running.load()) {
        printf("[rsp] the SP task thread is inside %s and has not returned\n", m->name);
    }
}

// libultra's osSpTaskStartGo(OSTask*), called by the game's scheduler.
extern "C" void re2_osSpTaskStartGo(uint8_t* rdram, void* ctx_) {
    recomp_context* ctx = (recomp_context*)ctx_;
    PTR(OSTask) task_ = (PTR(OSTask))ctx->r4;
    OSTask* task = TO_PTR(OSTask, task_);

    if (re2::trace_sched) {
        printf("[%6u ms] start task: type %u, text 0x%08" PRIX32 ", flags 0x%" PRIX32 "\n",
               re2::now_ms(), (unsigned)task->t.type, (uint32_t)task->t.ucode,
               (uint32_t)task->t.flags);
    }
    const Microcode* m = task->t.type == M_GFXTASK ? find_microcode(task->t.ucode) : nullptr;
    if (m == nullptr) {
        // A display list, or the audio task: stock routing.
        (task->t.type == M_GFXTASK ? display_lists : audio_tasks)++;
        ultramodern::submit_rsp_task(rdram, task_);
        return;
    }

    movie_tasks++;
    // A movie/image task submitted as a graphics task. Hand the SP task
    // thread a copy whose type is not M_GFXTASK; the wrapper above puts the
    // type back before the microcode sees it. Not M_AUDTASK either: the 3DS
    // platform drops tasks of that type when its audio is switched off, and
    // with them the movie. The scheduler is the only caller and one task of
    // this kind is in flight at a time.
    static PTR(OSTask) copy_ = NULLPTR;
    if (copy_ == NULLPTR) {
        uint8_t* host = static_cast<uint8_t*>(recomp::alloc(rdram, sizeof(OSTask)));
        copy_ = (PTR(OSTask))(int32_t)(uint32_t)((host - rdram) + 0x80000000U);
    }
    OSTask* copy = TO_PTR(OSTask, copy_);
    *copy = *task;
    copy->t.type = M_VIDTASK;
    ultramodern::submit_rsp_task(rdram, copy_);
}

// Hook at the start of 0x8009F60C, the movie's state machine, which the
// scheduler thread runs on every retrace. The flag at 0x801344F4 is set when
// a movie task is queued and cleared by the scheduler itself on the task's
// SP-done message, so the state machine must return to let that happen.
extern "C" int re2_movie_task_pending(uint8_t* rdram) {
    constexpr int32_t TASK_FLAG = (int32_t)0x801344F4;
    if (MEM_W(0, TASK_FLAG) == 0) {
        return 0;
    }
    movie_waits++;
    return 1;
}

// Hook in the scheduler loop, just after its osRecvMesg: the message is in
// the local at 0x20($sp).
extern "C" void re2_trace_sched_msg(uint8_t* rdram, void* ctx_) {
    if (!re2::trace_sched) {
        return;
    }
    recomp_context* ctx = (recomp_context*)ctx_;
    static const char* const names[16] = {
        "0 self", "1 SP done", "2 DP done", "3 retrace", "4 from thread 8", "5", "6", "7",
        "8 pre-NMI", "9", "10 AI", "11", "12", "13", "14", "15 timer",
    };
    uint32_t msg = (uint32_t)MEM_W(0x20, ctx->r29);
    printf("[%6u ms] sched msg %s\n", re2::now_ms(), msg < 16 ? names[msg] : "?");
}
