# Desktop (Phase 2) build of ink-ribbon. Used through tools/build_pc.sh.
#
# Inputs that must exist first, all git-ignored because they are derived
# from the ROM: generated/funcs/ and generated/overlay_map.inl
# (tools/recompile.sh).
cmake_minimum_required(VERSION 3.20)
project(ink-ribbon LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(RE2_TRACE "Record the most recently entered recompiled functions" ON)
option(RE2_PREEMPT "Preempt game threads at function entry, as the 3DS can (needs its runtime)" OFF)

set(GENERATED "${CMAKE_SOURCE_DIR}/generated")
if(NOT EXISTS "${GENERATED}/funcs/recomp_overlays.inl" OR NOT EXISTS "${GENERATED}/overlay_map.inl")
    message(FATAL_ERROR "generated/ is missing; run tools/build_split.sh and tools/recompile.sh")
endif()

# The runtime. By default the stock submodule; tools/build_pc.sh
# --3ds-runtime points this at the copy the 3DS build patches, to try that
# runtime where debugging is easy.
set(RE2_NMR_DIR "${CMAKE_SOURCE_DIR}/lib/N64ModernRuntime" CACHE PATH "N64ModernRuntime to build with")
option(RE2_NMR_IS_PATCHED "RE2_NMR_DIR already has patches/N64ModernRuntime applied" OFF)
add_subdirectory("${RE2_NMR_DIR}" "${CMAKE_BINARY_DIR}/lib/N64ModernRuntime")

# The windowed executable needs RT64 (lib/rt64), SDL2 and a Vulkan loader.
# -DRE2_WINDOWED=OFF builds only the headless one, which needs none of them.
option(RE2_WINDOWED "Build the windowed executable (RT64 + SDL2)" ON)
if(RE2_WINDOWED)
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/lib/rt64/CMakeLists.txt")
        message(FATAL_ERROR "lib/rt64 is missing; run: git submodule update --init --recursive")
    endif()
    # As Zelda64Recomp does: a static RT64 that takes an SDL window and
    # makes its Vulkan surface through SDL.
    set(RT64_STATIC TRUE)
    set(RT64_SDL_WINDOW_VULKAN TRUE)
    add_subdirectory(lib/rt64 "${CMAKE_BINARY_DIR}/rt64" EXCLUDE_FROM_ALL)
    target_include_directories(rt64 PRIVATE "${CMAKE_BINARY_DIR}/rt64/src")
endif()

set(NMR "${RE2_NMR_DIR}")
set(RECOMP_INCLUDES
    "${NMR}/N64Recomp/include"
    "${NMR}/librecomp/include"
    "${NMR}/ultramodern/include"
    "${NMR}/thirdparty"
    "${NMR}/thirdparty/concurrentqueue"
    "${CMAKE_SOURCE_DIR}/src/include")

# The recompiled game code.
file(GLOB FUNC_SOURCES CONFIGURE_DEPENDS "${GENERATED}/funcs/funcs_*.c")
add_library(RecompiledFuncs STATIC ${FUNC_SOURCES} "${GENERATED}/funcs/lookup.cpp")
target_include_directories(RecompiledFuncs PRIVATE "${GENERATED}/funcs" ${RECOMP_INCLUDES})
target_compile_options(RecompiledFuncs PRIVATE
    -O2 -g0 -fno-strict-aliasing -w
    # Calls to libultra functions that N64Recomp leaves to the runtime have no
    # prototype in funcs.h; the linker still catches any that do not exist.
    -Wno-error=implicit-function-declaration
    -include "${CMAKE_SOURCE_DIR}/src/include/re2_host.h")
target_compile_definitions(RecompiledFuncs PRIVATE RE2_TRACE=$<BOOL:${RE2_TRACE}> RE2_PREEMPT=$<BOOL:${RE2_PREEMPT}>)

# The recompiled RSP microcode (tools/recompile_rsp.sh).
file(GLOB RSP_SOURCES CONFIGURE_DEPENDS "${GENERATED}/rsp/*.cpp")
if(NOT RSP_SOURCES)
    message(FATAL_ERROR "generated/rsp/ is missing; run tools/recompile_rsp.sh")
endif()
# librecomp's RSP vector unit is a header compiled into each microcode. The
# submodule is not edited: the header is copied into the build directory,
# patches/N64ModernRuntime/ is applied to the copy, and the copy's
# directory comes first in the include path of the microcode only.
set(NMR_PATCHED "${CMAKE_BINARY_DIR}/N64ModernRuntime-patched")
set(RSP_VU_IMPL "librecomp/include/librecomp/rsp_vu_impl.hpp")
file(GLOB NMR_PATCHES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/patches/N64ModernRuntime/*.patch")
if(RE2_NMR_IS_PATCHED)
    set(NMR_PATCHES "")
endif()
find_program(PATCH_PROGRAM patch REQUIRED)
set(NMR_PATCH_COMMANDS "")
foreach(p ${NMR_PATCHES})
    list(APPEND NMR_PATCH_COMMANDS
        COMMAND ${PATCH_PROGRAM} -d "${NMR_PATCHED}" -p1 --binary --quiet -i "${p}")
endforeach()
add_custom_command(
    OUTPUT "${NMR_PATCHED}/${RSP_VU_IMPL}"
    COMMAND ${CMAKE_COMMAND} -E copy "${NMR}/${RSP_VU_IMPL}" "${NMR_PATCHED}/${RSP_VU_IMPL}"
    ${NMR_PATCH_COMMANDS}
    DEPENDS "${NMR}/${RSP_VU_IMPL}" ${NMR_PATCHES}
    COMMENT "Patching a copy of librecomp's rsp_vu_impl.hpp"
    VERBATIM)
add_custom_target(PatchedRuntimeHeaders DEPENDS "${NMR_PATCHED}/${RSP_VU_IMPL}")

add_library(RecompiledRsp STATIC ${RSP_SOURCES})
add_dependencies(RecompiledRsp PatchedRuntimeHeaders)
target_include_directories(RecompiledRsp BEFORE PRIVATE "${NMR_PATCHED}/librecomp/include")
target_include_directories(RecompiledRsp PRIVATE ${RECOMP_INCLUDES})
target_compile_options(RecompiledRsp PRIVATE -O2 -g0 -w
    # Replaces librecomp's SP DMA with one that knows the row count and skip.
    -include "${CMAKE_SOURCE_DIR}/src/include/re2_rsp.h")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    # librecomp's RSP vector unit uses SSE4.1 intrinsics on x86.
    target_compile_options(RecompiledRsp PRIVATE -march=nehalem)
endif()

add_executable(ink-ribbon-headless
    src/main/main_headless.cpp
    src/main/host.cpp
    src/main/list_check.cpp
    src/main/rom_stream.cpp
    src/game/audio.cpp
    src/game/boot.cpp
    src/game/movie.cpp
    src/game/musyx_native.cpp
    src/game/os.cpp
    src/game/overlays.cpp
    src/game/rom_read.cpp
    src/game/rsp.cpp
    src/game/rsp_check.cpp
    src/game/rsp_native.cpp
    src/game/trace.cpp)
target_include_directories(ink-ribbon-headless PRIVATE
    "${GENERATED}/funcs" "${GENERATED}" ${RECOMP_INCLUDES})
target_compile_definitions(ink-ribbon-headless PRIVATE
    RE2_TRACE=$<BOOL:${RE2_TRACE}> RE2_NMR_IS_PATCHED=$<BOOL:${RE2_NMR_IS_PATCHED}>)
target_compile_options(ink-ribbon-headless PRIVATE -Wall -Wextra -Wno-unused-parameter)
if(RE2_NMR_IS_PATCHED)
    # The 3DS renderer's interpreter and its reference renderer, for
    # RE2_LIST_CHECK (src/main/list_tools.hpp).
    set(RT64_3DS "${NMR}/../rt64-3ds")
    add_library(ListReader STATIC
        "${RT64_3DS}/src/renderer/rt64_3ds_dl.cpp"
        "${RT64_3DS}/src/renderer/rt64_3ds_interp.cpp"
        "${RT64_3DS}/tools/dl_test/refrender.cpp")
    target_include_directories(ListReader PUBLIC "${RT64_3DS}/src/renderer" "${RT64_3DS}/tools/dl_test")
    target_compile_options(ListReader PRIVATE -w)
    target_link_libraries(ink-ribbon-headless PRIVATE ListReader)
endif()
# Export symbols so crash reports can name recompiled functions.
target_link_options(ink-ribbon-headless PRIVATE -rdynamic)
find_package(Threads REQUIRED)
target_link_libraries(ink-ribbon-headless PRIVATE
    RecompiledFuncs RecompiledRsp librecomp ultramodern Threads::Threads ${CMAKE_DL_LIBS})

if(RE2_WINDOWED)
    find_package(SDL2 REQUIRED)
    add_executable(ink-ribbon
        src/main/main_window.cpp
        src/main/host.cpp
        src/main/rom_stream.cpp
        src/pc/rt64_context.cpp
        src/game/audio.cpp
    src/game/boot.cpp
    src/game/movie.cpp
    src/game/musyx_native.cpp
        src/game/os.cpp
        src/game/overlays.cpp
        src/game/rom_read.cpp
        src/game/rsp.cpp
        src/game/rsp_check.cpp
        src/game/rsp_native.cpp
        src/game/trace.cpp)
    set(RT64_DIR "${CMAKE_SOURCE_DIR}/lib/rt64")
    target_include_directories(ink-ribbon PRIVATE
        "${GENERATED}/funcs" "${GENERATED}" ${RECOMP_INCLUDES}
        "${RT64_DIR}/src" "${RT64_DIR}/src/rhi" "${RT64_DIR}/src/render"
        "${RT64_DIR}/src/contrib" "${RT64_DIR}/src/contrib/hlslpp/include"
        "${RT64_DIR}/src/contrib/dxc/inc"
        "${CMAKE_BINARY_DIR}/rt64/src"
        ${SDL2_INCLUDE_DIRS})
    target_compile_definitions(ink-ribbon PRIVATE
        RE2_TRACE=$<BOOL:${RE2_TRACE}> RE2_NMR_IS_PATCHED=0 HLSL_CPU RT64_SDL_WINDOW_VULKAN)
    target_compile_options(ink-ribbon PRIVATE -fno-strict-aliasing -fms-extensions)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_compile_options(ink-ribbon PRIVATE -march=nehalem)
    endif()
    target_link_options(ink-ribbon PRIVATE -rdynamic)
    target_link_libraries(ink-ribbon PRIVATE
        RecompiledFuncs RecompiledRsp librecomp ultramodern rt64 SDL2::SDL2
        Threads::Threads ${CMAKE_DL_LIBS})
endif()
