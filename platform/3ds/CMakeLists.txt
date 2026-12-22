# 3DS build of ink-ribbon. Used through tools/build_3ds.sh, which prepares
# build/3ds/src/ (the patched runtime and rt64-3ds) and passes rt64-3ds's
# devkitARM toolchain file.
cmake_minimum_required(VERSION 3.20)
project(ink-ribbon LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(GENERATED "${ROOT}/generated")
set(SRC_3DS "${ROOT}/build/3ds/src" CACHE PATH "Patched runtime and rt64-3ds (tools/build_3ds.sh)")
set(RT64_3DS_DIR "${SRC_3DS}/rt64-3ds")
set(RT64_3DS_NMR_DIR "${SRC_3DS}/N64ModernRuntime")

# The game sees 4 MiB (main_3ds.cpp). The model has 8: above the game's
# memory is one page for main_3ds.cpp and then the runtime's heap, which
# holds a single task structure (src/game/rsp.cpp).
set(RT64_3DS_MEM_SIZE_MB 8)
set(RT64_3DS_HEAP_START 0x80401000)
add_subdirectory("${RT64_3DS_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/rt64-3ds")

set(RECOMP_INCLUDES
    "${RT64_3DS_NMR_DIR}/N64Recomp/include"
    "${RT64_3DS_NMR_DIR}/librecomp/include"
    "${RT64_3DS_NMR_DIR}/ultramodern/include"
    "${RT64_3DS_NMR_DIR}/thirdparty"
    "${RT64_3DS_NMR_DIR}/thirdparty/concurrentqueue"
    "${RT64_3DS_DIR}/include"
    "${ROOT}/src/include")

# The recompiled game code. src/include/trace.h puts rt64-3ds's preemption
# check at the start of every function.
file(GLOB FUNC_SOURCES CONFIGURE_DEPENDS "${GENERATED}/funcs/funcs_*.c")
add_library(RecompiledFuncs STATIC ${FUNC_SOURCES} "${GENERATED}/funcs/lookup.cpp")
target_include_directories(RecompiledFuncs PRIVATE "${GENERATED}/funcs" ${RECOMP_INCLUDES})
target_compile_options(RecompiledFuncs PRIVATE
    -O2 -fno-strict-aliasing -w
    # The runtime ends a game thread with a C++ exception thrown through these
    # functions; without the tables that is abort().
    -funwind-tables
    $<$<COMPILE_LANGUAGE:C>:-Wno-error=implicit-function-declaration>
    -include "${ROOT}/src/include/re2_host.h")

# Off once the port runs: a few percent more code and time per call.
option(RE2_TRACE "Keep the running function's name for the bring-up report" ON)
target_compile_definitions(RecompiledFuncs PRIVATE RE2_TRACE=$<BOOL:${RE2_TRACE}>)

# The recompiled RSP microcode, on librecomp's scalar vector unit (the
# ARM11 has no NEON).
file(GLOB RSP_SOURCES CONFIGURE_DEPENDS "${GENERATED}/rsp/*.cpp")
add_library(RecompiledRsp STATIC ${RSP_SOURCES})
target_include_directories(RecompiledRsp PRIVATE ${RECOMP_INCLUDES})
target_compile_options(RecompiledRsp PRIVATE -O2 -fno-strict-aliasing -w
    -include "${ROOT}/src/include/re2_rsp.h")

execute_process(COMMAND git describe --always --dirty WORKING_DIRECTORY "${ROOT}"
    OUTPUT_VARIABLE BUILD_ID OUTPUT_STRIP_TRAILING_WHITESPACE)

add_executable(ink-ribbon
    main_3ds.cpp
    status_3ds.cpp
    "${ROOT}/src/game/audio.cpp"
    "${ROOT}/src/game/boot.cpp"
    "${ROOT}/src/game/movie.cpp"
    "${ROOT}/src/game/musyx_native.cpp"
    "${ROOT}/src/game/os.cpp"
    "${ROOT}/src/game/overlays.cpp"
    "${ROOT}/src/game/rom_read.cpp"
    "${ROOT}/src/game/rsp.cpp"
    "${ROOT}/src/game/rsp_native.cpp")
target_include_directories(ink-ribbon PRIVATE "${GENERATED}/funcs" "${GENERATED}" ${RECOMP_INCLUDES})
target_compile_options(ink-ribbon PRIVATE -O2 -fno-strict-aliasing -Wall -Wextra -Wno-unused-parameter)
set_source_files_properties(main_3ds.cpp PROPERTIES COMPILE_DEFINITIONS "INK_RIBBON_BUILD_ID=\"${BUILD_ID}\"")
target_link_libraries(ink-ribbon PRIVATE
    recomp_3ds rt64_3ds RecompiledFuncs RecompiledRsp ultramodern librecomp citro3d ctru m)
target_link_options(ink-ribbon PRIVATE
    "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/ink-ribbon.map"
    # main_3ds.cpp sees every audio buffer and rate change the game makes.
    "-Wl,--wrap=osAiSetNextBuffer_recomp" "-Wl,--wrap=osAiSetFrequency_recomp"
    # status_3ds.cpp stops writing before the SD card is unmounted.
    "-Wl,--wrap=__appExit")

add_3dsx(ink-ribbon TITLE "ink-ribbon" DESCRIPTION "Static recompilation for the 3DS")
