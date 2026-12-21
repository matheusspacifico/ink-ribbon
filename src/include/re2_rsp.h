// Force-included (-include) into every file under generated/rsp/.
//
// RSPRecomp emits DO_DMA_READ / DO_DMA_WRITE for writes to SP_RD_LEN and
// SP_WR_LEN, and librecomp/rsp.hpp implements them as "copy (value + 1)
// bytes". The register is really three fields, and this game's movie
// microcode uses all of them (it writes two rows of a picture with one
// DMA, value 0x060013BF):
//
//   bits  0-11  length of one row minus 1, rounded up to 8 bytes
//   bits 12-19  number of rows minus 1
//   bits 20-31  bytes to skip in RDRAM after each row (multiple of 8)
//
// Both addresses are 8-byte aligned and are left pointing past the end of
// the transfer, as on the console. These definitions replace librecomp's.
#ifndef RE2_RSP_H
#define RE2_RSP_H

#include "librecomp/rsp.hpp"

static inline void re2_sp_dma(uint8_t* rdram, uint32_t& mem_addr, uint32_t& dram_addr,
                              uint32_t len_reg, bool to_rdram) {
    uint32_t length = ((len_reg & 0xFFF) | 7) + 1;
    uint32_t count = ((len_reg >> 12) & 0xFF) + 1;
    uint32_t skip = (len_reg >> 20) & 0xFF8;
    uint32_t mem = mem_addr & 0xFF8;
    uint32_t dram = dram_addr & 0xFFFFF8;
    // DMEM only: none of the microcode here loads code at run time, and
    // RSPRecomp would need an overlay configuration if one did.
    assert((mem_addr & 0x1000) == 0);
    for (uint32_t row = 0; row < count; row++) {
        for (uint32_t i = 0; i < length; i++) {
            if (to_rdram) {
                MEM_B(0, (int64_t)(int32_t)(dram + 0x80000000U)) = RSP_MEM_B(0, mem);
            }
            else {
                RSP_MEM_B(0, mem) = MEM_B(0, (int64_t)(int32_t)(dram + 0x80000000U));
            }
            mem = (mem + 1) & 0xFFF;
            dram = (dram + 1) & 0xFFFFFF;
        }
        dram = (dram + skip) & 0xFFFFFF;
    }
    mem_addr = (mem_addr & 0x1000) | mem;
    dram_addr = dram;
}

#undef DO_DMA_READ
#undef DO_DMA_WRITE
#define DO_DMA_READ(rd_len) re2_sp_dma(rdram, dma_mem_address, dma_dram_address, (rd_len), false)
#define DO_DMA_WRITE(wr_len) re2_sp_dma(rdram, dma_mem_address, dma_dram_address, (wr_len), true)

#endif
