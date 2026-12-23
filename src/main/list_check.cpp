#include "list_tools.hpp"

#if RE2_NMR_IS_PATCHED

#include <mutex>

#include "list_frame.hpp"

struct ListCheck::Impl {
    explicit Impl(uint8_t* rdram) : reading(rdram) {}
    ListFrame reading;
    std::string dir;
    std::vector<double> times;
    size_t next = 0;
};

namespace {
// Copied after each list, for the report, which another thread prints.
std::mutex totals_mutex;
bool active = false;
rt64_3ds::InterpreterStats totals;
uint32_t frames = 0, draws = 0, max_draws = 0, max_vertices = 0;
uint32_t odd_frames = 0;    // not four lists, or the last one without a full sync
}

ListCheck::ListCheck(uint8_t* rdram) {
    std::string dir;
    std::vector<double> times;
    if (!parse_times("RE2_LIST_CHECK", dir, times)) return;
    impl = std::make_unique<Impl>(rdram);
    impl->dir = dir;
    impl->times = times;
    active = true;
}
ListCheck::~ListCheck() = default;

void ListCheck::list(const OSTask* task) {
    if (impl == nullptr) return;
    ListFrame& r = impl->reading;
    bool end = r.add(task);
    if (end && impl->next < impl->times.size() && host::game_seconds() >= impl->times[impl->next]) {
        char name[32];
        snprintf(name, sizeof(name), "/frame%05.1f.ppm", impl->times[impl->next++]);
        if (!r.draw(impl->dir + name)) fprintf(stderr, "[lists] cannot write %s%s\n", impl->dir.c_str(), name);
    }
    std::lock_guard lock{ totals_mutex };
    totals = r.reader.stats();
    if (!end) return;
    frames++;
    uint32_t n = (uint32_t)r.frame.draws.size();
    draws += n;
    if (n > max_draws) max_draws = n;
    if (r.frame.verts.size() > max_vertices) max_vertices = r.frame.verts.size();
    // The game's very first list is an overlay alone.
    if ((r.lists != 4 && frames > 1) || !r.synced) odd_frames++;
}

void ListCheck::report() {
    std::lock_guard lock{ totals_mutex };
    if (!active) return;
    printf("[lists] %u frames, %u draws, at most %u draws and %u vertices in one\n", frames, draws, max_draws, max_vertices);
    printf("[lists] S2DEX2: %u pictures and %u text screens drawn, %u depth images left out, %u other commands not drawn\n",
           totals.bg_copies, totals.bg_1cycs, totals.depth_copies, totals.s2dex_ignored);
    bool ok = frames > 0 && odd_frames == 0 && totals.unknown == 0 && totals.tex_unresolved == 0 && totals.dl_depth_overflow == 0;
    printf("[lists] %s: %u unknown commands, %u textures not found, %u calls too deep, %u frames of another shape\n", ok ? "ok" : "FAILED",
           totals.unknown, totals.tex_unresolved, totals.dl_depth_overflow, odd_frames);
}

#else

struct ListCheck::Impl {};
ListCheck::ListCheck(uint8_t*) {
    if (std::getenv("RE2_LIST_CHECK") != nullptr) {
        fprintf(stderr, "RE2_LIST_CHECK needs a build on the 3DS's runtime (tools/build_pc.sh --3ds-runtime)\n");
        std::exit(2);
    }
}
ListCheck::~ListCheck() = default;
void ListCheck::list(const OSTask*) {}
void ListCheck::report() {}

#endif
