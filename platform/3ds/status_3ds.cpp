#include "status_3ds.hpp"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

#include <3ds.h>

#include "game_profile.h"
#include "recomp3ds.h"
#include "recomp3ds_internal.h"
#include "ultramodern/ultramodern.hpp"

#include "re2.hpp"

// ultramodern's counters (mesgqueue.cpp): 0 events queued, 1 events dropped
// because the game's queue was full, 2 thread switches, 4 retraces.
extern "C" volatile uint32_t ultramodern_dbg_counts[8];

namespace {

constexpr const char* STATUS_PATH = "sdmc:/3ds/ink-ribbon/status.txt";
constexpr const char* LOG_PATH = "sdmc:/3ds/ink-ribbon/log.txt";
constexpr int SCREEN_ROW = 8;

LightLock file_lock;
uint32_t start_ms = 0;
std::atomic<uint8_t*> game_rdram{ nullptr };
std::atomic<uint32_t> audio_buffers{ 0 };
std::atomic<uint32_t> audio_peak{ 0 };

// Notes made while the game runs, for the reporter thread to write: the card
// takes about 0.2 s for a line, during which the game thread that made the
// note would stop every other game thread too.
struct Note {
    uint32_t ms;
    char text[96];
};
constexpr uint32_t MAX_NOTES = 16;
LightLock notes_lock;       // never held while a file is used
Note notes[MAX_NOTES];
uint32_t notes_made = 0, notes_written = 0;

void write_line(const char* text, uint32_t ms = re2::now_ms() - start_ms) {
    LightLock_Lock(&file_lock);
    if (FILE* f = fopen(STATUS_PATH, "a")) {
        fprintf(f, "[%4u.%03u] %s\n", (unsigned)(ms / 1000), (unsigned)(ms % 1000), text);
        fclose(f);
    }
    LightLock_Unlock(&file_lock);
}

void write_notes() {
    for (;;) {
        Note note;
        LightLock_Lock(&notes_lock);
        bool any = notes_written != notes_made;
        if (any) {
            note = notes[notes_written++ % MAX_NOTES];
        }
        LightLock_Unlock(&notes_lock);
        if (!any) {
            return;
        }
        write_line(note.text, note.ms);
    }
}

long log_size() {
    struct stat st;
    LightLock_Lock(&file_lock);
    long size = stat(LOG_PATH, &st) == 0 ? (long)st.st_size : -1;
    LightLock_Unlock(&file_lock);
    return size;
}

// Each game thread as id:queue. The queue is the message queue (or the run
// queue) it waits in; "run" is the one thread that is in none.
void describe_threads(uint8_t* rdram, char* out, size_t size) {
    ultramodern::ThreadLoad loads[16];
    size_t n = ultramodern::get_thread_loads(loads, 16);
    size_t used = 0;
    out[0] = '\0';
    for (size_t i = 0; i < n && used + 24 < size; i++) {
        uint32_t offset = (uint32_t)loads[i].thread & 0x7FFFFFFFu;
        if (offset >= 0x400000) {
            continue;
        }
        const OSThread* t = reinterpret_cast<const OSThread*>(rdram + offset);
        uint32_t queue = (uint32_t)t->queue;
        used += queue == 0
            ? (size_t)snprintf(out + used, size - used, "%d:run ", (int)t->id)
            : (size_t)snprintf(out + used, size - used, "%d:%06lX ", (int)t->id, (unsigned long)(queue & 0xFFFFFF));
    }
}

// Runs and times of each recompiled microcode.
void describe_microcodes(char* out, size_t size) {
    re2::MicrocodeTime times[8];
    size_t n = re2::microcode_times(times, 8);
    size_t used = 0;
    out[0] = '\0';
    for (size_t i = 0; i < n && used + 80 < size; i++) {
        unsigned average = times[i].average_us / 100, max = times[i].max_us / 100;
        used += (size_t)snprintf(out + used, size - used, "| %s %lu runs, average %u.%u ms, max %u.%u ms ",
            times[i].name, (unsigned long)times[i].runs, average / 10, average % 10, max / 10, max % 10);
        if (times[i].not_native != 0 && used + 80 < size) {
            used += (size_t)snprintf(out + used, size - used, "(%lu not native) ", (unsigned long)times[i].not_native);
        }
    }
}

// How long the program has been open, at the right of the row with its name
// (the settings menu leaves that row alone): the times in status.txt. The
// cursor is put back, because the platform's boot messages follow it.
void show_clock(bool game_running) {
    unsigned seconds = (unsigned)((re2::now_ms() - start_ms) / 1000);
    recomp3ds::screen_printf("\x1b[s\x1b[1;34H%3u:%02u\x1b[u", seconds / 60, seconds % 60);
    if (!game_running) {
        // The main thread writes the screen's cache out only once the game
        // runs; until then it is hashing the ROM.
        u16 w = 0, h = 0;
        if (u8* fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &w, &h)) {
            svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)fb,
                (u32)w * h * gspGetBytesPerPixel(gfxGetScreenFormat(GFX_BOTTOM)));
        }
    }
}

void reporter(void*) {
    uint32_t last_vi = 0, last_switches = 0, last_lists = 0;
    for (int tick = 1;; tick++) {
        svcSleepThread(1000000000ll);
        uint8_t* rdram = game_rdram.load();
        show_clock(rdram != nullptr);
        write_notes();
        if (rdram == nullptr) {
            if (tick % 5 == 0) {
                char line[80];
                snprintf(line, sizeof(line), "waiting for the game to start; log.txt %ld bytes", log_size());
                write_line(line);
            }
            continue;
        }
        re2::TaskCounts tasks = re2::task_counts();
        uint32_t vi = ultramodern_dbg_counts[4], switches = ultramodern_dbg_counts[2];
        const char* function = recomp3ds_trace_func;
        char threads[200];
        describe_threads(rdram, threads, sizeof(threads));

        if (!recomp3ds::settings_menu_open()) {
            recomp3ds::screen_printf(
                "\x1b[%d;0Hretraces %lu (%lu/s)  switches %lu/s\x1b[K\n"
                "lists %lu (%lu/s)  movie tasks %lu\x1b[K\n"
                "audio tasks %lu buffers %lu peak %lu\x1b[K\n"
                "microcode: %.28s\x1b[K\n"
                "in: %.34s\x1b[K\n"
                "%.38s\x1b[K\n%.38s\x1b[K\n",
                SCREEN_ROW, (unsigned long)vi, (unsigned long)(vi - last_vi),
                (unsigned long)(switches - last_switches), (unsigned long)tasks.display_lists,
                (unsigned long)(tasks.display_lists - last_lists), (unsigned long)tasks.movie,
                (unsigned long)tasks.audio, (unsigned long)audio_buffers.load(),
                (unsigned long)audio_peak.load(), tasks.running ? tasks.running : "-",
                function ? function : "-", threads, strlen(threads) > 38 ? threads + 38 : "");
        }
        if (tick <= 20 || tick % 5 == 0) {
            char line[480];
            unsigned host_threads = 0, thread_limit = 0;
            recomp3ds::thread_budget(&host_threads, &thread_limit);
            snprintf(line, sizeof(line),
                "vi %lu (+%lu) switches +%lu events %lu dropped %lu | lists %lu (+%lu) audio tasks %lu movie tasks %lu waits %lu "
                "microcode %s | buffers %lu peak %lu queued %u | in %s | %s| host threads %u/%u | log.txt %ld",
                (unsigned long)vi, (unsigned long)(vi - last_vi), (unsigned long)(switches - last_switches),
                (unsigned long)ultramodern_dbg_counts[0], (unsigned long)ultramodern_dbg_counts[1],
                (unsigned long)tasks.display_lists, (unsigned long)(tasks.display_lists - last_lists),
                (unsigned long)tasks.audio, (unsigned long)tasks.movie,
                (unsigned long)tasks.movie_waits, tasks.running ? tasks.running : "-",
                (unsigned long)audio_buffers.load(), (unsigned long)audio_peak.load(),
                (unsigned)recomp3ds::audio_frames_queued(), function ? function : "-", threads,
                host_threads, thread_limit, log_size());
            write_line(line);
            describe_microcodes(line, sizeof(line));
            if (line[0] != '\0') {
                write_line(line);
            }
            // And have the platform's log written out to the card itself.
            recomp3ds::log_sync();
        }
        last_vi = vi;
        last_switches = switches;
        last_lists = tasks.display_lists;
    }
}

} // namespace

void status::start() {
    LightLock_Init(&file_lock);
    LightLock_Init(&notes_lock);
    start_ms = re2::now_ms();
    mkdir("sdmc:/3ds/ink-ribbon", 0777);
    if (FILE* f = fopen(STATUS_PATH, "w")) {
        fclose(f);
    }
    // Above every game and runtime thread, so that it still reports when one
    // of them spins; it sleeps nearly all the time.
    threadCreate(reporter, nullptr, 16 * 1024, 0x26, 0, true);
}

// Linker wrap (CMakeLists.txt): libctru's __appExit unmounts the SD card, and
// every way out of the program goes through it (rt64-3ds's finish_exit calls
// it without exit(), so atexit would not do). The reporter thread is still
// running then; caught inside fclose, it crashed the console on the way out.
// The lock is kept, so that nothing here touches a file any more.
extern "C" void __real___appExit(void);
extern "C" void __wrap___appExit(void) {
    LightLock_Lock(&file_lock);
    __real___appExit();
}

void status::note(const char* fmt, ...) {
    char text[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (game_rdram.load() == nullptr) {
        write_line(text);
        return;
    }
    LightLock_Lock(&notes_lock);
    if (notes_made - notes_written < MAX_NOTES) {
        Note& note = notes[notes_made++ % MAX_NOTES];
        note.ms = re2::now_ms() - start_ms;
        snprintf(note.text, sizeof(note.text), "%.95s", text);
    }
    LightLock_Unlock(&notes_lock);
}

void status::game_started(uint8_t* rdram) { game_rdram.store(rdram); }

void status::audio_buffer(const int16_t* samples, size_t count) {
    int peak = 0;
    for (size_t i = 0; i < count; i++) {
        int v = abs(samples[i]);
        peak = v > peak ? v : peak;
    }
    if ((uint32_t)peak > audio_peak.load()) {
        audio_peak.store((uint32_t)peak);
    }
    audio_buffers.fetch_add(1);
}
