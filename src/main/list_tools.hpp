// Looking at the game's display lists on the PC, for the 3DS renderer.
// Everything written here is game data: never commit it.
//
// RE2_CAPTURE="DIR,SECONDS[,SECONDS...]" writes the eight lists (two frames)
// after each of those times (game time) to DIR, for tools/dl_replay.sh.
//
// RE2_LIST_CHECK=1 runs rt64-3ds's interpreter, with our patches, on every
// list of the run, as the 3DS would. RE2_LIST_CHECK="DIR,SECONDS..." also
// draws the first frame after each time to DIR with rt64-3ds's reference
// renderer. The report's last line must start with "[lists] ok". Only in the
// builds on the 3DS's patched runtime (tools/build_pc.sh --3ds-runtime).
#ifndef RE2_MAIN_LIST_TOOLS_HPP
#define RE2_MAIN_LIST_TOOLS_HPP

#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "ultramodern/ultramodern.hpp"

#include "host.hpp"
#include "re2_render.hpp"

// Reads "DIR,SECONDS,..." from an environment variable; false if it is not set.
inline bool parse_times(const char* variable, std::string& dir, std::vector<double>& times) {
    const char* env = std::getenv(variable);
    if (env == nullptr) return false;
    std::string text = env;
    size_t pos = text.find(',');
    dir = text.substr(0, pos);
    while (pos != std::string::npos) {
        times.push_back(atof(text.c_str() + pos + 1));
        pos = text.find(',', pos + 1);
    }
    return true;
}

// Display lists on disk: the OSTask and then 16 MiB of memory as the list's
// reader would see it, which is the format of rt64-3ds's dl_test. An index
// says in which order lists and buffer swaps came.
class ListCapture {
public:
    explicit ListCapture(uint8_t* rdram_) : rdram(rdram_) {
        if (!parse_times("RE2_CAPTURE", dir, times)) return;
        index = fopen((dir + "/index.txt").c_str(), "w");
        if (index == nullptr) {
            perror(dir.c_str());
            std::exit(2);
        }
    }
    void list(const OSTask* task) {
        if (index == nullptr) return;
        if (starts_frame(task) && left == 0 && next < times.size() && host::game_seconds() >= times[next]) {
            left = CAPTURE_LISTS;
            at = times[next++];
            n = 0;
        }
        if (left == 0) return;
        char name[64];
        snprintf(name, sizeof(name), "t%05.1f_%02d.bin", at, n++);
        FILE* f = fopen((dir + "/" + name).c_str(), "wb");
        bool ok = f != nullptr && fwrite(task, sizeof(OSTask), 1, f) == 1 && fwrite(rdram, 16 << 20, 1, f) == 1;
        if (f != nullptr) ok = fclose(f) == 0 && ok;
        fprintf(index, "%s %.3f s microcode 0x%08" PRIX32 " data 0x%08" PRIX32 " origin 0x%08" PRIX32 "%s\n", name,
                host::game_seconds(), (uint32_t)task->t.ucode, (uint32_t)task->t.data_ptr, origin, ok ? "" : " WRITE FAILED");
        left--;
        fflush(index);
    }
    void screen() {
        const ultramodern::renderer::ViRegs* vi = ultramodern::renderer::get_vi_regs();
        if (index == nullptr || vi->VI_ORIGIN_REG == origin) return;
        origin = vi->VI_ORIGIN_REG;
        if (left > 0) {
            fprintf(index, "    %.3f s the VI shows 0x%08" PRIX32 ", width %" PRIu32 ", x scale 0x%" PRIX32 ", y scale 0x%" PRIX32
                    ", h 0x%08" PRIX32 ", v 0x%08" PRIX32 ", status 0x%" PRIX32 "\n", host::game_seconds(), origin,
                    vi->VI_WIDTH_REG, vi->VI_X_SCALE_REG, vi->VI_Y_SCALE_REG, vi->VI_H_START_REG, vi->VI_V_START_REG, vi->VI_STATUS_REG);
        }
    }
private:
    // The list after a frame's last one.
    bool starts_frame(const OSTask* task) {
        bool first = after_end;
        after_end = (uint32_t)task->t.ucode == re2::FRAME_END_UCODE;
        return first;
    }
    bool after_end = false;
    static constexpr int CAPTURE_LISTS = 8;
    uint8_t* rdram;
    std::string dir;
    std::vector<double> times;
    size_t next = 0;
    FILE* index = nullptr;
    int left = 0, n = 0;
    double at = 0.0;
    uint32_t origin = 0;
};

class ListCheck {
public:
    explicit ListCheck(uint8_t* rdram);
    ~ListCheck();
    void list(const OSTask* task);
    static void report();
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

#endif
