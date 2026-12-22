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
    for (int i = 2; i < argc; i++) {
        OSTask task;
        FILE* f = fopen(argv[i], "rb");
        if (f == nullptr || fread(&task, sizeof(task), 1, f) != 1 || fread(rdram.data(), rdram.size(), 1, f) != 1) {
            fprintf(stderr, "cannot read %s\n", argv[i]);
            return 1;
        }
        fclose(f);
        reading.add(&task);
        printf("%s: %zu draws, %u vertices so far\n", argv[i], reading.frame.draws.size(), reading.frame.verts.size());
    }
    const rt64_3ds::InterpreterStats& s = reading.reader.stats();
    printf("%dx%d, S2DEX2 commands not drawn %u, unknown %u, textures not found %u\n", reading.frame.frame_w, reading.frame.frame_h,
           s.s2dex_ignored, s.unknown, s.tex_unresolved);
    return reading.draw(argv[1]) ? 0 : 1;
}
