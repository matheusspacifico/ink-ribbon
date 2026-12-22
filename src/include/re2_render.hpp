// What a display-list renderer has to know about the game, shared by the 3DS
// entry point and the PC tools. Found by capturing lists: docs/ROM_NOTES.md,
// "Graphics".
#ifndef RE2_RENDER_HPP
#define RE2_RENDER_HPP

#include <cstdint>

namespace re2 {

// A frame is four lists: depth image, picture, scene, overlay. The overlay is
// the only one that starts in F3DEX2.Rej, and the buffer swap follows it.
constexpr uint32_t FRAME_END_UCODE = 0x8001F7C0;

// The frame sizes, by the colour image's width: title and menus, opening
// screens and stills, rooms. All are shown at about 4:3.
struct FrameSize { uint16_t w, h; };
constexpr FrameSize FRAME_SIZES[] = { { 320, 240 }, { 356, 215 }, { 328, 215 } };
constexpr float DISPLAY_ASPECT = 4.0f / 3.0f;

} // namespace re2

#endif
