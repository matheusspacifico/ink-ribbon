// Host replacements for things the boot segment does to hardware directly.
#include <cinttypes>
#include <cstdio>

#include "recomp.h"
#include "librecomp/game.hpp"

#include "re2.hpp"
#include "re2_host.h"

// boot_load_main_segment reads the compressed main segment with
// osPiRawStartDma(OS_READ, rom offset, buffer, size) and then polls the PI
// status until the transfer ends. librecomp's osPiRawStartDma is a stub that
// aborts, and there is no PI manager yet at that point, so the read is done
// here: the `jal` is patched out and this hook runs in its place with the
// same arguments ($a1 = cartridge offset, $a2 = buffer, $a3 = size).
extern "C" void re2_hook_boot_rom_read(uint8_t* rdram, void* ctx_) {
    recomp_context* ctx = (recomp_context*)ctx_;
    uint32_t rom_offset = (uint32_t)ctx->r5;
    gpr dest = ctx->r6;
    uint32_t size = (uint32_t)ctx->r7;
    if (re2::verbose) {
        printf("[boot] raw ROM read 0x%" PRIX32 " bytes from ROM 0x%" PRIX32 " to 0x%08" PRIX32 "\n",
               size, rom_offset, (uint32_t)dest);
    }
    recomp::do_rom_read(rdram, dest, 0x10000000u + rom_offset, size);
}
