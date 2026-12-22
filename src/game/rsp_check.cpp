// RE2_RSP_CHECK (PC hosts): before each RSP task runs, runs it several times
// on copies of the game's memory and compares what the copies hold after.
//
// For every task that has a native version (rsp_native.cpp):
//   native  the microcode against the native version, on the game's data
//   made up the same on data chosen to reach what the game's does not: noise
//           for a picture, and for the resize task other dither thresholds;
//           for MusyX, whose data is full of addresses and counts, noise for
//           the samples and new values for the numbers that may vary freely
// For every task, MusyX included:
//   stale   the microcode against itself, with noise in the DMEM that was
//           not loaded for this task. A difference means that the task
//           depends on what the one before left there, which a native
//           version does not reproduce.
//
// The comparison covers all of the memory a task can address, so a stray
// write counts as well.
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <vector>

#include "librecomp/rsp.hpp"

#include "re2.hpp"

namespace {

constexpr uint32_t GAME_MEMORY = 8 * 1024 * 1024;  // copied from the game
constexpr uint32_t DMA_RANGE = 16 * 1024 * 1024;   // what an SP DMA address reaches
constexpr uint32_t DMEM_SIZE = 0x1000;
constexpr uint32_t DMEM_TASK = 0xFC0;

struct Count {
    const char* name;
    uint32_t tasks, compared, different, declined;
    uint32_t made_up, made_up_different, made_up_declined;
    uint32_t stale, stale_different, failed;
};
Count counts[8];

uint32_t noise_state = 0x2545F491;
uint32_t noise() {
    noise_state ^= noise_state << 13;
    noise_state ^= noise_state >> 17;
    noise_state ^= noise_state << 5;
    return noise_state;
}

Count* count_for(const char* name) {
    for (Count& c : counts) {
        if (c.name == nullptr) {
            c.name = name;
        }
        if (strcmp(c.name, name) == 0) {
            return &c;
        }
    }
    return nullptr;
}

// True if they differ; reports the first few.
bool compare(const char* name, const char* what, const uint8_t* expected, const uint8_t* actual) {
    if (memcmp(expected, actual, DMA_RANGE) == 0) {
        return false;
    }
    static int reported = 0;
    uint32_t first = DMA_RANGE, bytes = 0;
    for (uint32_t i = 0; i < DMA_RANGE; i++) {
        if (expected[i ^ 3] != actual[i ^ 3]) {
            first = first == DMA_RANGE ? i : first;
            bytes++;
        }
    }
    if (reported++ < 20) {
        printf("[check] %s, %s: %" PRIu32 " bytes differ, the first at 0x%08" PRIX32 ": %02X, should be %02X\n",
               name, what, bytes, first + 0x80000000U, actual[first ^ 3], expected[first ^ 3]);
        fflush(stdout);
    }
    return true;
}

uint32_t get_word(const uint8_t* memory, uint32_t addr) {
    uint32_t v;
    memcpy(&v, memory + (addr & 0xFFFFFC), 4);
    return v;
}
void set_word(uint8_t* memory, uint32_t addr, uint32_t v) { memcpy(memory + (addr & 0xFFFFFC), &v, 4); }
uint32_t get_half(const uint8_t* memory, uint32_t addr) {
    return (get_word(memory, addr) >> ((addr & 2) != 0 ? 0 : 16)) & 0xFFFF;
}
void set_noise(uint8_t* memory, uint32_t addr, uint32_t size) {
    for (uint32_t i = 0; i < size; i += 4) {
        set_word(memory, addr + i, noise());
    }
}

// Changes a MusyX task in `memory` into another valid one. The layout of its
// data is in docs/ROM_NOTES.md, "Audio". What has to fit together stays as it
// is: addresses, sizes, counts and the positions where a voice ends or loops.
void make_up_musyx(uint8_t* memory, uint32_t data, uint32_t blocks) {
    for (uint32_t i = 0; i < blocks; i++, data += 0xA10) {
        set_word(memory, data + 4, noise() & noise()); // voices that stopped
        uint32_t state = get_word(memory, data + 8);
        set_noise(memory, state, 0x100 + 0x198);
        if (uint32_t echo = get_word(memory, data + 0xC)) {
            uint32_t length = get_word(memory, echo + 4), taps = get_half(memory, echo + 8);
            set_noise(memory, get_word(memory, echo), length * 2);
            set_word(memory, echo + 8, taps << 16 | (noise() & 0xFFFF));
            for (uint32_t tap = 0; tap < taps; tap++) {
                // Any delay, or one that reads a few samples past the end of
                // the delay line, back at its start.
                uint32_t position = get_half(memory, data + 2) * 192;
                set_word(memory, echo + 0xC + tap * 4,
                         (noise() & 3) != 0 ? noise() % (length + 1) : position + 192 - noise() % 16);
            }
            set_noise(memory, echo + 0x2C, 0x1C); // gains and filter
        }
        uint32_t voice = data + 0x10;
        if (get_half(memory, voice + 0x2C) == 0) {
            continue;
        }
        for (;; voice += 0x50) {
            int32_t from = 0;
            for (uint32_t bus = 0; bus < 4; bus++) {
                // From one random volume to another, 1 in 4 times constant.
                // Some start like the bus before, and some are next to 0,
                // because a native version may treat both separately.
                uint32_t kind = noise(), range = (kind & 0x300) == 0 ? 14 : 1;
                from = (kind & 3) == 0 ? from : (int32_t)noise() >> range;
                int32_t to = (int32_t)noise() >> range;
                set_word(memory, voice + bus * 4, (uint32_t)from);
                set_word(memory, voice + 0x10 + bus * 4, (noise() & 3) == 0 ? 0 : (uint32_t)((to - from) / 191));
            }
            uint32_t pitch = get_half(memory, voice + 0x22);
            set_word(memory, voice + 0x20, noise() << 16 | noise() % (pitch + 1));
            uint32_t counts = get_word(memory, voice + 0x3C), frames = counts >> 24, skip = (counts >> 8) & 0xFF;
            for (uint32_t segment = 0x24; segment <= 0x30; segment += 12) {
                bool used = segment == 0x24 ||
                            (frames != 0 ? ((counts >> 16) & 0xFF) != 0 : get_half(memory, voice + 0x42) != 0);
                for (uint32_t part = 0; used && part < 2; part++) {
                    set_noise(memory, get_word(memory, voice + segment + part * 4),
                              get_half(memory, voice + segment + 8 + part * 2));
                }
            }
            if (frames != 0) {
                set_noise(memory, get_word(memory, voice + 0x40), 0x100);
                // Plain samples in the same place: the game has few of them.
                if ((noise() & 3) == 0) {
                    skip &= 3;
                    bool loop = ((counts >> 16) & 0xFF) != 0;
                    set_word(memory, voice + 0x3C, skip << 8);
                    set_word(memory, voice + 0x40, (frames * 32 - skip) << 16 | (loop ? 1 : 0));
                }
            }
            if (get_word(memory, voice + 0x44) != 0) {
                break;
            }
        }
    }
}

} // namespace

void re2::check_rsp_task(uint8_t* rdram, uint32_t ucode_addr, const RspCheckTask& task) {
    static std::vector<uint8_t> before(DMA_RANGE), expected(DMA_RANGE), actual(DMA_RANGE), random, musyx;
    if (random.empty()) {
        random.resize(GAME_MEMORY + 0x10000);
        for (size_t i = 0; i < random.size(); i += 4) {
            uint32_t v = noise();
            memcpy(&random[i], &v, 4);
        }
    }
    Count& count = *count_for(task.name);
    uint32_t n = count.tasks++;

    uint8_t task_dmem[DMEM_SIZE];
    memcpy(task_dmem, dmem, DMEM_SIZE);
    // One copy, because other threads of the game keep writing.
    memcpy(before.data(), rdram, GAME_MEMORY);

    auto run_recompiled = [&](std::vector<uint8_t>& memory, const uint8_t* from, const uint8_t* with_dmem) {
        memcpy(memory.data(), from, GAME_MEMORY);
        memcpy(dmem, with_dmem, DMEM_SIZE);
        if (task.recompiled(memory.data(), ucode_addr) != RspExitReason::Broke) {
            count.failed++;
        }
    };
    auto run_native = [&](std::vector<uint8_t>& memory, const uint8_t* from, const uint8_t* with_dmem) {
        memcpy(memory.data(), from, GAME_MEMORY);
        memcpy(dmem, with_dmem, DMEM_SIZE);
        return task.native(memory.data());
    };

    uint8_t changed_dmem[DMEM_SIZE];
    memcpy(changed_dmem, task_dmem, DMEM_SIZE);
    // MusyX runs 30 times a second: made-up data for one task in 4 keeps the
    // game close to its normal speed.
    bool is_musyx = strcmp(task.name, "musyx") == 0;
    if (task.native != nullptr && (!is_musyx || n % 4 == 0)) {
        // On odd runs of the resize task the picture stays: noise seldom has
        // the similar neighbours that its dither looks for.
        const uint8_t* data = &random[(n * 0x1008) & 0xFFF8];
        if (strcmp(task.name, "resize") == 0) {
            changed_dmem[0x62 ^ 3] = 0;
            changed_dmem[0x63 ^ 3] = (uint8_t)noise();
            data = (n & 1) != 0 ? before.data() : data;
        }
        else if (is_musyx) {
            musyx.assign(before.begin(), before.begin() + GAME_MEMORY);
            uint32_t address, blocks;
            memcpy(&address, &changed_dmem[DMEM_TASK + 0x30], 4);
            memcpy(&blocks, &changed_dmem[DMEM_TASK + 0x34], 4);
            make_up_musyx(musyx.data(), address, blocks);
            data = musyx.data();
        }
        run_recompiled(expected, data, changed_dmem);
        if (run_native(actual, data, changed_dmem)) {
            count.made_up++;
            count.made_up_different += compare(task.name, "made up", expected.data(), actual.data());
        }
        else {
            count.made_up_declined++;
        }
    }

    run_recompiled(expected, before.data(), task_dmem);
    if (task.native != nullptr) {
        if (run_native(actual, before.data(), task_dmem)) {
            count.compared++;
            count.different += compare(task.name, "native", expected.data(), actual.data());
        }
        else {
            count.declined++;
        }
    }

    memcpy(changed_dmem, task_dmem, DMEM_SIZE);
    for (uint32_t i = task.data_size & ~3U; i < DMEM_TASK; i += 4) {
        uint32_t v = noise();
        memcpy(&changed_dmem[i], &v, 4);
    }
    run_recompiled(actual, before.data(), changed_dmem);
    count.stale++;
    count.stale_different += compare(task.name, "stale DMEM", expected.data(), actual.data());

    memcpy(dmem, task_dmem, DMEM_SIZE);
}

void re2::print_rsp_check() {
    if (rsp_check == nullptr) {
        return;
    }
    uint32_t bad = 0;
    for (const Count& c : counts) {
        if (c.name == nullptr) {
            break;
        }
        printf("[check] %-22s native: %" PRIu32 " runs, %" PRIu32 " differ, %" PRIu32 " declined | made up: %" PRIu32
               " runs, %" PRIu32 " differ, %" PRIu32 " declined | stale DMEM: %" PRIu32 " runs, %" PRIu32
               " differ | %" PRIu32 " failed\n", c.name, c.compared, c.different, c.declined, c.made_up,
               c.made_up_different, c.made_up_declined, c.stale, c.stale_different, c.failed);
        bad += c.different + c.declined + c.made_up_different + c.made_up_declined + c.stale_different + c.failed;
    }
    printf("[check] %s\n", bad == 0 ? "ok: 0 differences" : "FAILED");
}
