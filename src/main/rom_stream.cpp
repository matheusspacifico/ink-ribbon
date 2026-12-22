// --stream: read the ROM from its file as the game asks for it, the way the
// 3DS build does, instead of holding it in memory. Only with the patched
// runtime (tools/build_pc.sh --3ds-runtime); the stock one has no RomStream.
//
// Besides proving that path, it simulates the 3DS's block cache (rt64-3ds,
// src/platform/rom_stream.cpp: fixed-size blocks, least recently used one
// replaced, the block after a miss read ahead) at several sizes at once and
// reports how often the game would have had to wait for the SD card.
//
// RE2_ROM_DELAY=<ms>[:<worst ms>] makes the game really wait that long each
// time the 3DS's cache (2 MiB of 128 KiB blocks) would have had to read the
// card, every eighth time the worst.
#include "host.hpp"

#if RE2_NMR_IS_PATCHED
#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

#include "re2.hpp"

namespace {

struct Cache {
    uint32_t block_kib;
    uint32_t total_kib;
    std::vector<uint32_t> blocks{};     // most recently used last
    uint64_t misses = 0;
    // Most misses in any one second, and the count for the current second.
    uint32_t worst_second = 0, this_second = 0, second = 0;

    bool holds(uint64_t offset, size_t size) const {
        uint32_t bytes = block_kib * 1024;
        for (uint64_t b = offset / bytes; b <= (offset + size - 1) / bytes; b++) {
            if (std::find(blocks.begin(), blocks.end(), (uint32_t)b) == blocks.end()) {
                return false;
            }
        }
        return true;
    }
    bool touch(uint32_t block) {
        auto it = std::find(blocks.begin(), blocks.end(), block);
        bool hit = it != blocks.end();
        if (hit) {
            blocks.erase(it);
        }
        else if (blocks.size() >= total_kib / block_kib) {
            blocks.erase(blocks.begin());
        }
        blocks.push_back(block);
        return hit;
    }
    void read(uint64_t offset, size_t size, uint32_t now_s) {
        if (now_s != second) {
            second = now_s;
            this_second = 0;
        }
        uint32_t bytes = block_kib * 1024;
        for (uint64_t b = offset / bytes; b <= (offset + size - 1) / bytes; b++) {
            if (!touch((uint32_t)b)) {
                misses++;
                worst_second = std::max(worst_second, ++this_second);
                touch((uint32_t)b + 1);
            }
        }
    }
};

Cache caches[] = {
    { 32, 2048 }, { 128, 2048 }, { 128, 4096 }, { 128, 8192 }, { 64, 4096 },
};

FILE* rom_file = nullptr;
std::mutex stream_mutex;    // the file and everything below
std::mutex card_mutex;      // one simulated card read at a time
uint64_t reads = 0, bytes_read = 0;

const Cache& console_cache = caches[1];
uint32_t delay_ms = 0, worst_delay_ms = 0;
// Reads and simulated waits by the thread that asked: game threads by their
// OSThread id (the game's go up to 9), host threads as the last entry.
constexpr int HOST = 16;
struct Asked {
    uint32_t reads, waits, waited_ms;
} asked[HOST + 1];

int asking_thread() {
    int id = re2::trace_thread();
    return id >= 0 && id < HOST ? id : HOST;
}

bool stream_open(const std::filesystem::path& path, uint64_t* size) {
    rom_file = fopen(path.string().c_str(), "rb");
    if (rom_file == nullptr) {
        return false;
    }
    fseek(rom_file, 0, SEEK_END);
    *size = (uint64_t)ftell(rom_file);
    printf("[stream] ROM streamed from %s\n", path.string().c_str());
    return true;
}

void read_file(uint64_t offset, uint8_t* dst, size_t size) { // stream_mutex held
    if (fseek(rom_file, (long)offset, SEEK_SET) != 0 || fread(dst, 1, size, rom_file) != size) {
        fprintf(stderr, "[stream] cannot read %zu bytes at ROM 0x%" PRIX64 "\n", size, offset);
        std::abort();
    }
    reads++;
    bytes_read += size;
    asked[asking_thread()].reads++;
}

void stream_read(uint64_t offset, uint8_t* dst, size_t size) {
    std::lock_guard card{ card_mutex };
    uint32_t missed = 0, ms = 0;
    {
        std::lock_guard lock{ stream_mutex };
        if (!console_cache.holds(offset, size)) {
            missed = 1;
            ms = (console_cache.misses + 1) % 8 == 0 ? worst_delay_ms : delay_ms;
        }
    }
    if (ms != 0) {
        if (re2::verbose) {
            printf("[%" PRIu32 " ms] [stream] thread %d waits %" PRIu32 " ms for ROM 0x%" PRIX64 "\n",
                   re2::now_ms(), asking_thread(), ms, offset);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    std::lock_guard lock{ stream_mutex };
    read_file(offset, dst, size);
    Asked& by = asked[asking_thread()];
    by.waits += missed;
    by.waited_ms += ms;
    for (Cache& c : caches) {
        c.read(offset, size, re2::now_ms() / 1000);
    }
}

// What the console's cache has does not wait for the card.
bool stream_read_cached(uint64_t offset, uint8_t* dst, size_t size) {
    std::lock_guard lock{ stream_mutex };
    if (!console_cache.holds(offset, size)) {
        return false;
    }
    read_file(offset, dst, size);
    for (Cache& c : caches) {
        c.read(offset, size, re2::now_ms() / 1000);
    }
    return true;
}

const recomp::RomStream stream = { stream_open, stream_read, stream_read_cached };

} // namespace

void host::use_rom_stream() {
    if (const char* s = getenv("RE2_ROM_DELAY")) {
        char* end;
        delay_ms = worst_delay_ms = (uint32_t)strtoul(s, &end, 10);
        if (*end == ':') {
            worst_delay_ms = (uint32_t)strtoul(end + 1, nullptr, 10);
        }
    }
    recomp::set_rom_stream(&stream);
}

void host::print_rom_stream_report() {
    if (rom_file == nullptr) {
        return;
    }
    std::lock_guard lock{ stream_mutex };
    printf("[stream] %" PRIu64 " reads, %" PRIu64 " KiB\n", reads, bytes_read / 1024);
    for (const Cache& c : caches) {
        printf("[stream]   cache %5u KiB of %3u KiB blocks: %" PRIu64 " waits for the card, "
               "at most %u in one second\n", c.total_kib, c.block_kib, c.misses, c.worst_second);
    }
    for (int i = 0; i <= HOST; i++) {
        const Asked& by = asked[i];
        if (by.reads != 0) {
            printf("[stream]   %s %d: %" PRIu32 " reads, %" PRIu32 " waits for the card, %" PRIu32 " ms\n",
                   i == HOST ? "host threads" : "game thread", i == HOST ? 0 : i, by.reads, by.waits, by.waited_ms);
        }
    }
}
#else
#include <cstdio>
#include <cstdlib>

void host::use_rom_stream() {
    fprintf(stderr, "--stream needs a build made with tools/build_pc.sh --3ds-runtime\n");
    std::exit(2);
}
void host::print_rom_stream_report() {}
#endif
