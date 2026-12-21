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

set(GENERATED "${CMAKE_SOURCE_DIR}/generated")
if(NOT EXISTS "${GENERATED}/funcs/recomp_overlays.inl" OR NOT EXISTS "${GENERATED}/overlay_map.inl")
    message(FATAL_ERROR "generated/ is missing; run tools/build_split.sh and tools/recompile.sh")
endif()

add_subdirectory(lib/N64ModernRuntime)

set(NMR "${CMAKE_SOURCE_DIR}/lib/N64ModernRuntime")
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
target_compile_definitions(RecompiledFuncs PRIVATE RE2_TRACE=$<BOOL:${RE2_TRACE}>)

# The recompiled RSP microcode (tools/recompile_rsp.sh).
file(GLOB RSP_SOURCES CONFIGURE_DEPENDS "${GENERATED}/rsp/*.cpp")
if(NOT RSP_SOURCES)
    message(FATAL_ERROR "generated/rsp/ is missing; run tools/recompile_rsp.sh")
endif()
add_library(RecompiledRsp STATIC ${RSP_SOURCES})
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
    src/game/boot.cpp
    src/game/os.cpp
    src/game/overlays.cpp
    src/game/rsp.cpp
    src/game/trace.cpp)
target_include_directories(ink-ribbon-headless PRIVATE
    "${GENERATED}/funcs" "${GENERATED}" ${RECOMP_INCLUDES})
target_compile_definitions(ink-ribbon-headless PRIVATE RE2_TRACE=$<BOOL:${RE2_TRACE}>)
target_compile_options(ink-ribbon-headless PRIVATE -Wall -Wextra -Wno-unused-parameter)
# Export symbols so crash reports can name recompiled functions.
target_link_options(ink-ribbon-headless PRIVATE -rdynamic)
find_package(Threads REQUIRED)
target_link_libraries(ink-ribbon-headless PRIVATE
    RecompiledFuncs RecompiledRsp librecomp ultramodern Threads::Threads ${CMAKE_DL_LIBS})
