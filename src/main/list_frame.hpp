// Reads the lists of a frame as rt64-3ds does on the console, with the settings
// platform/3ds/main_3ds.cpp gives it. Used by list_check.cpp and dl_replay.cpp.
#ifndef RE2_MAIN_LIST_FRAME_HPP
#define RE2_MAIN_LIST_FRAME_HPP

#include <iterator>
#include <string>

#include "ultramodern/ultra64.h"

#include "refrender.h"
#include "rt64_3ds_dl.h"

#include "re2_render.hpp"

struct ListFrame {
    explicit ListFrame(uint8_t* rdram_) : rdram(rdram_), reader(rdram_) {
        rt64_3ds::ScreenGeometry sizes[std::size(re2::FRAME_SIZES)];
        for (size_t i = 0; i < std::size(sizes); i++) {
            sizes[i] = rt64_3ds::ScreenGeometry::make(re2::FRAME_SIZES[i].w, re2::FRAME_SIZES[i].h, re2::DISPLAY_ASPECT);
        }
        reader.set_screen(sizes[0]);
        reader.set_image_sizes(sizes, (int)std::size(sizes));
        reader.set_clip_to_frame(true);
    }
    // True when this was the frame's last list.
    bool add(const OSTask* task) {
        if (complete) {
            frame.clear();
            lists = 0;
        }
        reader.set_start_ucode((uint32_t)task->t.ucode_data & 0x1FFFFFFFu);
        synced = reader.run((uint32_t)task->t.data_ptr, frame);
        lists++;
        complete = (uint32_t)task->t.ucode == re2::FRAME_END_UCODE;
        return complete;
    }
    // The textures are read from RDRAM here, not when each list was read.
    bool draw(const std::string& path) const {
        RefOptions options;
        options.geo = rt64_3ds::ScreenGeometry::make(frame.frame_w, frame.frame_h, re2::DISPLAY_ASPECT);
        options.clip_to_frame = true;
        return ref_render(rdram, frame, options, path.c_str());
    }

    uint8_t* rdram;
    rt64_3ds::Interpreter reader;
    rt64_3ds::FrameRecord frame;
    int lists = 0;
    bool synced = false, complete = false;
};

#endif
