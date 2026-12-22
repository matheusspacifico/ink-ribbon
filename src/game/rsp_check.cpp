// RE2_RSP_CHECK (PC hosts): before each RSP task runs, runs it several times
// on copies of the game's memory and compares what the copies hold after.
//
// For every task that has a native version (rsp_native.cpp):
//   native  the microcode against the native version, on the game's data
//   made up the same on data chosen to reach what the game's does not: noise
//           for a picture, and for the resize task other dither thresholds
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

} // namespace

void re2::check_rsp_task(uint8_t* rdram, uint32_t ucode_addr, const RspCheckTask& task) {
    static std::vector<uint8_t> before(DMA_RANGE), expected(DMA_RANGE), actual(DMA_RANGE), random;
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
    if (task.native != nullptr) {
        // On odd runs of the resize task the picture stays: noise seldom has
        // the similar neighbours that its dither looks for.
        const uint8_t* data = &random[(n * 0x1008) & 0xFFF8];
        if (strcmp(task.name, "resize") == 0) {
            changed_dmem[0x62 ^ 3] = 0;
            changed_dmem[0x63 ^ 3] = (uint8_t)noise();
            data = (n & 1) != 0 ? before.data() : data;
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
