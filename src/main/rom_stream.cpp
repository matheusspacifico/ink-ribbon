// --stream: read the ROM from its file as the game asks for it, the way the
// 3DS build does, instead of holding it in memory. Only with the patched
// runtime (tools/build_pc.sh --3ds-runtime); the stock one has no RomStream.
//
// Besides proving that path, it simulates the 3DS's block cache (rt64-3ds,
// src/platform/rom_stream.cpp: fixed-size blocks, least recently used one
// replaced, the block after a miss read ahead) at several sizes at once and
// reports how often the game would have had to wait for the SD card.
#include "host.hpp"

#if RE2_NMR_IS_PATCHED
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <mutex>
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
std::mutex stream_mutex;
uint64_t reads = 0, bytes_read = 0;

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

void stream_read(uint64_t offset, uint8_t* dst, size_t size) {
    std::lock_guard lock{ stream_mutex };
    if (fseek(rom_file, (long)offset, SEEK_SET) != 0 || fread(dst, 1, size, rom_file) != size) {
        fprintf(stderr, "[stream] cannot read %zu bytes at ROM 0x%" PRIX64 "\n", size, offset);
        std::abort();
    }
    reads++;
    bytes_read += size;
    for (Cache& c : caches) {
        c.read(offset, size, re2::now_ms() / 1000);
    }
}

const recomp::RomStream stream = { stream_open, stream_read };

} // namespace

void host::use_rom_stream() { recomp::set_rom_stream(&stream); }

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
