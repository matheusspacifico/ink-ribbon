// Maps recompiled sections in and out as the game loads its overlays.
// Design: docs/RECOMP_DESIGN.md, section 3. ROM facts: docs/ROM_NOTES.md.
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "recomp.h"
#include "librecomp/overlays.hpp"
#include "ultramodern/ultramodern.hpp"

#include "re2.hpp"
#include "re2_host.h"

// One SectionTableEntry per executable ELF section, from N64Recomp.
#include "recomp_overlays.inl"

// librecomp exports these without declaring them in a header.
extern "C" void load_overlay_by_id(uint32_t id, uint32_t ram_addr);
extern "C" void unload_overlay_by_id(uint32_t id);

namespace {

// Overlay table index -> (offset in the expanded image, address, size).
// Written by tools/recompile.sh from build/expanded_map.tsv. Indices 1-38
// are the overlays as linked; 39-66 are the slot B copies of 11-38.
struct OverlayMapEntry {
    uint32_t index;
    uint32_t expanded_rom;
    uint32_t vram;
    uint32_t size;
};
const OverlayMapEntry overlay_map[] = {
#include "overlay_map.inl"
};

constexpr uint32_t OVERLAY_TABLE = 0x80012150;  // "OVERLAYTABLENUMC", entries follow
constexpr uint32_t TABLE_ENTRIES = 66;
constexpr uint32_t FIRST_SLOT_B_ENTRY = 39;
constexpr uint32_t SLOT_B_OFFSET = 28;          // entry n + 28 relocates overlay n
constexpr uint32_t MAX_ID = 66;

// For load_overlay_by_id: id (overlay table index) -> section_table index.
int section_by_id[MAX_ID + 1];

struct Loaded {
    uint32_t id;
    uint32_t start;
    uint32_t end;
};
std::vector<Loaded> loaded;

struct TableEntry {
    uint32_t cart_addr;
    uint32_t stored_size;
    uint32_t start;
    uint32_t end;
};

TableEntry read_entry(uint8_t* rdram, uint32_t index) {
    int32_t base = (int32_t)(OVERLAY_TABLE + index * 16);
    return {
        (uint32_t)MEM_W(0, base),
        (uint32_t)MEM_W(4, base),
        (uint32_t)MEM_W(8, base),
        (uint32_t)MEM_W(12, base),
    };
}

const OverlayMapEntry* map_entry(uint32_t id) {
    for (const OverlayMapEntry& e : overlay_map) {
        if (e.index == id) {
            return &e;
        }
    }
    return nullptr;
}

[[noreturn]] void fatal(const char* what, uint32_t src, uint32_t dest, uint32_t size) {
    fprintf(stderr, "[overlay] %s (source 0x%08" PRIX32 ", destination 0x%08" PRIX32
                    ", stored size 0x%" PRIX32 ")\n", what, src, dest, size);
    ULTRAMODERN_QUICK_EXIT();
}

void map_section(uint32_t id, uint32_t dest) {
    const OverlayMapEntry* me = map_entry(id);
    if (me == nullptr || section_by_id[id] < 0) {
        fatal("no recompiled section for this overlay", id, dest, 0);
    }
    uint32_t end = dest + me->size;

    for (auto it = loaded.begin(); it != loaded.end();) {
        if (it->start < end && dest < it->end) {
            if (re2::verbose) {
                printf("[overlay] unmap entry %" PRIu32 " at 0x%08" PRIX32 "\n", it->id, it->start);
            }
            unload_overlay_by_id(it->id);
            it = loaded.erase(it);
        }
        else {
            ++it;
        }
    }

    load_overlay_by_id(id, dest);
    loaded.push_back({ id, dest, end });
    printf("[overlay] map entry %" PRIu32 " at 0x%08" PRIX32 "-0x%08" PRIX32 "\n", id, dest, end);
    fflush(stdout);
}

} // namespace

void re2::register_overlays() {
    // librecomp sorts the section table by ROM address when it starts; the
    // positions recorded below are only right if it is already sorted.
    for (size_t i = 1; i < ARRLEN(section_table); i++) {
        if (section_table[i].rom_addr < section_table[i - 1].rom_addr) {
            fprintf(stderr, "section table is not in ROM order at %zu\n", i);
            std::abort();
        }
    }
    for (int& s : section_by_id) {
        s = -1;
    }
    for (const OverlayMapEntry& e : overlay_map) {
        for (size_t i = 0; i < ARRLEN(section_table); i++) {
            if (section_table[i].rom_addr == e.expanded_rom) {
                if (section_table[i].ram_addr != e.vram || section_table[i].size != e.size) {
                    fprintf(stderr, "overlay %" PRIu32 ": section and overlay map disagree; "
                                    "rerun tools/build_split.sh and tools/recompile.sh\n", e.index);
                    std::abort();
                }
                section_by_id[e.index] = (int)i;
            }
        }
    }

    recomp::overlays::overlay_section_table_data_t sections {
        .code_sections = section_table,
        .num_code_sections = ARRLEN(section_table),
        .total_num_sections = num_sections,
    };
    recomp::overlays::overlays_by_index_t overlays {
        .table = section_by_id,
        .len = ARRLEN(section_by_id),
    };
    recomp::overlays::register_overlays(sections, overlays);
}

// Hook at the first instruction of inflate_from_rom (0x800045DC):
// $a1 = source, $a2 = destination, $a3 = stored size.
extern "C" void re2_hook_inflate(uint8_t* rdram, void* ctx_) {
    recomp_context* ctx = (recomp_context*)ctx_;
    uint32_t src = (uint32_t)ctx->r5;
    uint32_t dest = (uint32_t)ctx->r6;
    uint32_t stored = (uint32_t)ctx->r7;

    // Which overlay table entry is being inflated?
    uint32_t found = 0;
    bool from_cart = (src >> 28) == 0xB;
    for (uint32_t i = 1; i < FIRST_SLOT_B_ENTRY; i++) {
        TableEntry e = read_entry(rdram, i);
        if (e.stored_size == 0 || e.stored_size != stored) {
            continue;
        }
        // The boot loader reads main into RAM first and inflates from
        // there, so that one call can only be recognised by destination.
        if (from_cart ? (e.cart_addr == src) : (e.start == dest)) {
            if (found != 0) {
                fatal("two overlay table entries match", src, dest, stored);
            }
            found = i;
        }
    }
    if (found == 0) {
        return;     // a data file
    }

    TableEntry e = read_entry(rdram, found);
    uint32_t id = found;
    if (dest != e.start) {
        // Loaded at another entry's address: must be its slot B patch entry.
        uint32_t b = found + SLOT_B_OFFSET;
        if (b > TABLE_ENTRIES || read_entry(rdram, b).start != dest) {
            fatal("code inflated to an address that is neither its own nor its slot B entry's",
                  src, dest, stored);
        }
        id = b;
    }
    map_section(id, dest);
}
