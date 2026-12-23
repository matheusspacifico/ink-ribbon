// Reads captured display lists (RE2_CAPTURE, list_tools.hpp) as the 3DS does and
// draws the frame with rt64-3ds's reference renderer. Built by
// tools/dl_replay.sh.
#include <cstdio>
#include <vector>

#include "list_frame.hpp"

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: dl_replay OUT.ppm LIST.bin...   (the lists of one frame, in order)\n");
        return 2;
    }
    std::vector<uint8_t> rdram(16 << 20);
    ListFrame reading(rdram.data());
    // Twice: the first time for the state a frame starts with, such as the depth
    // buffer's address, which only the overlay list gives.
    rt64_3ds::InterpreterStats before;
    for (int i = 2; i < 2 * argc - 2; i++) {
        const char* name = argv[i < argc ? i : i - argc + 2];
        if (i == argc) {
            before = reading.reader.stats();
            reading.complete = true;
        }
        OSTask task;
        FILE* f = fopen(name, "rb");
        if (f == nullptr || fread(&task, sizeof(task), 1, f) != 1 || fread(rdram.data(), rdram.size(), 1, f) != 1) {
            fprintf(stderr, "cannot read %s\n", name);
            return 1;
        }
        fclose(f);
        reading.add(&task);
        if (i >= argc) printf("%s: %zu draws, %u vertices so far\n", name, reading.frame.draws.size(), reading.frame.verts.size());
    }
    const rt64_3ds::InterpreterStats& s = reading.reader.stats();
    printf("%dx%d, pictures %u, text screens %u, depth images left out %u, other S2DEX2 commands not drawn %u, unknown %u, textures not found %u\n",
           reading.frame.frame_w, reading.frame.frame_h, s.bg_copies - before.bg_copies, s.bg_1cycs - before.bg_1cycs,
           s.depth_copies - before.depth_copies,
           s.s2dex_ignored - before.s2dex_ignored, s.unknown - before.unknown, s.tex_unresolved - before.tex_unresolved);
    return reading.draw(argv[1]) ? 0 : 1;
}
