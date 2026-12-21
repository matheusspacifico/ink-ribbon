// RSP tasks that are not display lists.
//
// ultramodern sends every task whose type is not M_GFXTASK here. For this
// game that is the MusyX audio task (type 2). Whether its microcode is
// recompiled with RSPRecomp or replaced by an HLE implementation has not
// been decided (docs/RECOMP_DESIGN.md, section 5). Until it is, the task is
// reported and completed without running anything: the game's scheduler
// gets its "task done" message, and the output buffer is left untouched.
#include <cinttypes>
#include <cstdio>
#include <mutex>
#include <set>

#include "librecomp/rsp.hpp"

#include "re2.hpp"

namespace {
RspExitReason not_implemented(uint8_t* rdram, uint32_t ucode_addr) {
    (void)rdram;
    (void)ucode_addr;
    return RspExitReason::Broke;
}
} // namespace

RspUcodeFunc* re2::get_rsp_microcode(const OSTask* task) {
    static std::mutex mutex;
    static std::set<uint32_t> seen;
    std::lock_guard lock{ mutex };
    if (seen.insert(task->t.ucode).second) {
        printf("[rsp] task type %" PRIu32 " with microcode at 0x%08" PRIX32
               " is not implemented; completing it without running\n",
               task->t.type, task->t.ucode);
        fflush(stdout);
    }
    return not_implemented;
}
