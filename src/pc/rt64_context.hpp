// The runtime's renderer interface implemented with RT64.
#ifndef RE2_PC_RT64_CONTEXT_HPP
#define RE2_PC_RT64_CONTEXT_HPP

#include <cstdint>
#include <memory>

#include "ultramodern/renderer_context.hpp"

namespace pc {
    std::unique_ptr<ultramodern::renderer::RendererContext> create_render_context(
        uint8_t* rdram, ultramodern::renderer::WindowHandle window, bool developer_mode);
}

#endif
