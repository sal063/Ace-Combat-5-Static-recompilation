cmake_minimum_required(VERSION 3.20)
project(ps2recomp_ac5 C CXX)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(GEN_OPT "-O1")
set(CMAKE_C_FLAGS_RELEASE "-O2")
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

option(PS2_DIAG "compile the entry histogram and the guest-store watch in" OFF)

# The program name; per-game code is guarded by ps2_game.h.
set(PS2_GAME "ac5")

find_package(Threads REQUIRED)

if(APPLE)
  # Homebrew prefix (Apple Silicon: /opt/homebrew, Intel: /usr/local)
  execute_process(COMMAND brew --prefix OUTPUT_VARIABLE BREW_PREFIX
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(BREW_PREFIX)
    list(APPEND CMAKE_PREFIX_PATH "${BREW_PREFIX}")
    set(ENV{PKG_CONFIG_PATH} "${BREW_PREFIX}/lib/pkgconfig:$ENV{PKG_CONFIG_PATH}")
  endif()
endif()
find_package(Vulkan REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED sdl3>=3.4.0)

set(PS2_GENERATED_DIR "generated" CACHE STRING
    "recompiler output directory, relative to the source tree")
set(GEN_DIR "${CMAKE_SOURCE_DIR}/${PS2_GENERATED_DIR}")

file(GLOB GENERATED_SOURCES CONFIGURE_DEPENDS "${GEN_DIR}/ps2_code_*.c")
list(APPEND GENERATED_SOURCES
     "${GEN_DIR}/ps2_func_table.c"
     "${GEN_DIR}/ps2_image.c"
     "${GEN_DIR}/ps2_symbols.c")

if(NOT GENERATED_SOURCES)
  message(FATAL_ERROR
    "No generated sources. Run:\n"
    "  python -m ps2recomp <elf> -o generated --ida-db config/ida_db.json")
endif()

set(RUNTIME_SOURCES
    runtime/src/ps2_core.c
    runtime/src/ps2_hostprof.c
    runtime/src/ps2_hw.c
    runtime/src/ps2_jetfix.c
    runtime/src/ps2_moviefill.c
    runtime/src/ps2_gfxq.c
    runtime/src/ps2_gs.c
    runtime/src/ps2_gs_texskip.c
    runtime/src/ps2_vu.c
    runtime/src/ps2_ipu.c
    runtime/src/ps2_mfvideo.c
    runtime/src/ps2_movie.c
    runtime/src/ps2_movie_hook.c
    runtime/src/ps2_kernel.c
    runtime/src/ps2_continue.c
    runtime/src/ps2_spu2.c
    runtime/src/ps2_nustream.c
    runtime/src/ps2_memcard.c
    runtime/src/ps2_audio.c
    runtime/src/ps2_upmix.c
    runtime/src/ps2_sif.c
    runtime/src/ps2_vfs.c
    runtime/src/ps2_hle_test.c
    runtime/src/ps2_hle_sif.c
    runtime/src/ps2_hle_cdvd.c
    runtime/src/ps2_hle_pad.c
    runtime/src/ps2_hle_iop.c
    runtime/src/ps2_video.c
    runtime/src/ps2_state.c
    runtime/src/ps2_capture.c
    runtime/src/ps2_statecap.c
    runtime/src/ps2_settings.c
    runtime/src/ps2_screenshot.c
    runtime/src/ps2_update.c
    runtime/src/ps2_mod.c
    runtime/src/ps2_hook.c
    runtime/src/ps2_modapi.c
    runtime/src/ps2_patch.c
    runtime/src/ps2_params.c
    runtime/src/ps2_cockpit.c
    runtime/src/ps2_psm.c
    runtime/src/ps2_psm_hook.c
    runtime/src/ps2_lua.c
    runtime/src/ps2_texdump.c
    runtime/src/ps2_texrep.c
    runtime/src/ps2_texseen.c
    runtime/src/ps2_texhd.c
    runtime/src/ps2_wic.c
    runtime/src/ps2_ui.cpp
    runtime/src/rn/rn_census.c
    runtime/src/rn/rn_2d.c
    runtime/src/rn/rn_dump.c
    runtime/src/rn/rn_vp.c
    runtime/src/rn/rn_vp_model.c
    runtime/src/rn/rn_vp_terrain.c
    runtime/src/rn/rn_vp_shadow.c
    runtime/src/rn/rn_vp_sprite.c
    runtime/src/rn/rn_vp_load.c
    runtime/src/rn/rn_vp_lit.c
    runtime/src/rn/rn_vp_fx.c
    runtime/src/rn/rn_vp_flat.c
    runtime/src/rn/rn_vpfuzz.c
    runtime/src/rn/rn_intent.c
    runtime/src/rn/rn_fixes.c
    runtime/src/rn/rn_sun.c
    runtime/src/rn/rn_sky.c
    runtime/src/rn/rn_tri3d.c
    runtime/src/rn/rn_billboard.c
    runtime/src/rn/rn_worldtri.c
    runtime/src/rn/rn_screen.c
    runtime/src/rn/rn_tap.c
    runtime/src/ps2_main.c)

set(LUA_DIR "${CMAKE_SOURCE_DIR}/third_party/lua")
file(GLOB LUA_SOURCES CONFIGURE_DEPENDS "${LUA_DIR}/*.c")
add_library(lua54 STATIC ${LUA_SOURCES})
target_include_directories(lua54 PUBLIC "${LUA_DIR}")
set_source_files_properties(${LUA_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
target_compile_options(lua54 PRIVATE -O2)

set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/third_party/imgui")
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp)
set_source_files_properties(${IMGUI_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
list(APPEND RUNTIME_SOURCES ${IMGUI_SOURCES})

set(SHADER_NAMES gs.vert gs.frag gs_zcopy.frag colclip.frag present.vert present.frag
                 rn_vis.frag rn_sun.vert rn_sun.frag mesh.vert mesh.frag ao.frag)
set(SHADER_OUT "${CMAKE_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT}")

find_program(GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin")
if(NOT GLSLC)
  message(FATAL_ERROR "glslc not found; it ships with the Vulkan SDK")
endif()

set(SPV_FILES)
foreach(SH ${SHADER_NAMES})
  add_custom_command(
    OUTPUT "${SHADER_OUT}/${SH}.spv"
    COMMAND "${GLSLC}" -O "${CMAKE_SOURCE_DIR}/runtime/shaders/${SH}"
            -o "${SHADER_OUT}/${SH}.spv"
    DEPENDS "${CMAKE_SOURCE_DIR}/runtime/shaders/${SH}"
    COMMENT "glslc ${SH}")
  list(APPEND SPV_FILES "${SHADER_OUT}/${SH}.spv")
endforeach()
add_custom_target(shaders ALL DEPENDS ${SPV_FILES})

set(EMB_SHADERS_C "${CMAKE_BINARY_DIR}/ps2_embedded_shaders.c")
string(CONCAT EMB_SHADERS_BODY
"/* Auto-generated by CMake -- embeds compiled SPIR-V shaders for standalone launch. */\n"
"#include \"ps2_embedded.h\"\n"
"#include <stdalign.h>\n"
"#include <string.h>\n\n"
"#if defined(__has_embed)\n")
set(EMB_SHADERS_TABLE "")
foreach(SH ${SHADER_NAMES})
  string(REPLACE "." "_" SYM "${SH}")
  string(APPEND EMB_SHADERS_BODY
    "alignas(4) static const uint8_t emb_${SYM}[] = {\n"
    "#embed \"${SHADER_OUT}/${SH}.spv\"\n"
    "};\n")
  string(APPEND EMB_SHADERS_TABLE
    "    if (!strcmp(name, \"${SH}.spv\")) { *out_size = sizeof(emb_${SYM}); return emb_${SYM}; }\n")
endforeach()
string(APPEND EMB_SHADERS_BODY
"\nconst uint8_t *ps2_embedded_shader(const char *name, size_t *out_size) {\n"
"    if (!name || !out_size) return NULL;\n"
"${EMB_SHADERS_TABLE}"
"    *out_size = 0;\n"
"    return NULL;\n"
"}\n"
"#else\n"
"const uint8_t *ps2_embedded_shader(const char *name, size_t *out_size) {\n"
"    (void)name;\n"
"    if (out_size) *out_size = 0;\n"
"    return NULL;\n"
"}\n"
"#endif\n")
file(GENERATE OUTPUT "${EMB_SHADERS_C}" CONTENT "${EMB_SHADERS_BODY}")
set_source_files_properties("${EMB_SHADERS_C}" PROPERTIES
                            GENERATED TRUE
                            OBJECT_DEPENDS "${SPV_FILES}")

set(EMB_IMAGE_C "${CMAKE_BINARY_DIR}/ps2_embedded_image.c")
option(PS2_EMBED_IMAGE "build ps2_image.bin into the program; OFF for builds you give to others" ON)
if(PS2_EMBED_IMAGE AND EXISTS "${GEN_DIR}/ps2_image.bin")
  string(CONCAT EMB_IMAGE_BODY
"/* Auto-generated by CMake -- embeds ps2_image.bin for standalone ac5.exe. */\n"
"#include \"ps2_embedded.h\"\n\n"
"#if defined(__has_embed)\n"
"static const uint8_t emb_ps2_image[] = {\n"
"#embed \"${GEN_DIR}/ps2_image.bin\"\n"
"};\n"
"const uint8_t *ps2_embedded_image(size_t *out_size) {\n"
"    if (out_size) *out_size = sizeof(emb_ps2_image);\n"
"    return emb_ps2_image;\n"
"}\n"
"#else\n"
"const uint8_t *ps2_embedded_image(size_t *out_size) {\n"
"    if (out_size) *out_size = 0;\n"
"    return NULL;\n"
"}\n"
"#endif\n")
  file(GENERATE OUTPUT "${EMB_IMAGE_C}" CONTENT "${EMB_IMAGE_BODY}")
  set_source_files_properties("${EMB_IMAGE_C}" PROPERTIES
                              GENERATED TRUE
                              OBJECT_DEPENDS "${GEN_DIR}/ps2_image.bin")
else()
  string(CONCAT EMB_IMAGE_BODY
"#include \"ps2_embedded.h\"\n"
"const uint8_t *ps2_embedded_image(size_t *out_size) {\n"
"    if (out_size) *out_size = 0;\n"
"    return NULL;\n"
"}\n")
  file(GENERATE OUTPUT "${EMB_IMAGE_C}" CONTENT "${EMB_IMAGE_BODY}")
  set_source_files_properties("${EMB_IMAGE_C}" PROPERTIES GENERATED TRUE)
endif()

option(PS2_STANDALONE_WIN "Statically link SDL3 and winpthread on Windows/MinGW" ON)
set(PS2_SDL_LIBS ${SDL3_LIBRARIES})
set(PS2_THREAD_LIBS Threads::Threads)
set(PS2_EXTRA_WIN_LIBS)
if(WIN32)
  list(APPEND PS2_EXTRA_WIN_LIBS comdlg32)
  if(MINGW AND PS2_STANDALONE_WIN)
    find_library(SDL3_STATIC_LIB NAMES libSDL3.a HINTS ${SDL3_LIBRARY_DIRS})
    find_library(WINPTHREAD_STATIC_LIB NAMES libwinpthread.a HINTS ${SDL3_LIBRARY_DIRS})
    if(SDL3_STATIC_LIB)
      set(PS2_SDL_LIBS
          "${SDL3_STATIC_LIB}"
          kernel32 user32 gdi32 winmm imm32 ole32 oleaut32
          version uuid advapi32 setupapi shell32 dinput8)
      # Newer MSYS2 builds of the static SDL3 also need libiconv.
      if("iconv" IN_LIST SDL3_STATIC_LIBRARIES)
        find_library(ICONV_STATIC_LIB NAMES libiconv.a HINTS ${SDL3_LIBRARY_DIRS} REQUIRED)
        list(APPEND PS2_SDL_LIBS "${ICONV_STATIC_LIB}")
      endif()
    endif()
    if(WINPTHREAD_STATIC_LIB)
      set(PS2_THREAD_LIBS "${WINPTHREAD_STATIC_LIB}")
    endif()
  endif()
endif()

add_executable(${PS2_GAME} ${RUNTIME_SOURCES} ${GENERATED_SOURCES}
                   "${EMB_SHADERS_C}" "${EMB_IMAGE_C}")
target_include_directories(${PS2_GAME} PRIVATE runtime/include "${GEN_DIR}"
                                       ${IMGUI_DIR} ${IMGUI_DIR}/backends
                                       ${SDL3_INCLUDE_DIRS} ${Vulkan_INCLUDE_DIRS})
target_link_directories(${PS2_GAME} PRIVATE ${SDL3_LIBRARY_DIRS})
# zlib for texture dumps, linked statically so no extra DLL has to be copied.
get_filename_component(PS2_CC_BIN "${CMAKE_C_COMPILER}" DIRECTORY)
find_library(PS2_ZLIB NAMES libz.a z HINTS "${PS2_CC_BIN}/../lib" REQUIRED)
# xxHash (BSD-2-Clause), used to name textures the way PCSX2 does.
set_source_files_properties(runtime/src/ps2_texrep.c PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/third_party/xxhash")
target_link_libraries(${PS2_GAME} PRIVATE ${PS2_THREAD_LIBS} m ${CMAKE_DL_LIBS}
                                  ${PS2_SDL_LIBS} ${PS2_EXTRA_WIN_LIBS}
                                  Vulkan::Vulkan lua54 ${PS2_ZLIB})
if(NOT APPLE)
  target_link_options(${PS2_GAME} PRIVATE -static-libstdc++ -static-libgcc)
endif()
if(WIN32)
  # Windows' imaging component, for JPEG replacement textures.
  target_link_libraries(${PS2_GAME} PRIVATE windowscodecs ole32 uuid)
endif()

option(PS2_HOOK_ENTRIES "patchable entry sleds in generated code, for mod hooks" ON)
set(GEN_COMPILE_OPTIONS "${GEN_OPT}" "-DPS2_GENERATED_CODE=1")
if(PS2_HOOK_ENTRIES)
  list(APPEND GEN_COMPILE_OPTIONS "-fpatchable-function-entry=8")
endif()
set_source_files_properties(${GENERATED_SOURCES} PROPERTIES
                            COMPILE_OPTIONS "${GEN_COMPILE_OPTIONS}")

set(HOT_SOURCES runtime/src/ps2_vu.c runtime/src/ps2_gs.c
                runtime/src/ps2_gs_texskip.c runtime/src/ps2_hw.c)
set_source_files_properties(${HOT_SOURCES} PROPERTIES COMPILE_OPTIONS "-O3")

if(PS2_DIAG)
  target_compile_definitions(${PS2_GAME} PRIVATE PS2_DIAG=1)
endif()

target_compile_options(${PS2_GAME} PRIVATE
    -fno-strict-aliasing
    -fwrapv
    -Wall -Wextra
    -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)

if(WIN32)
  target_link_libraries(ac5 PRIVATE winhttp)   # the update check
endif()

set(REPLAY_SOURCES ${RUNTIME_SOURCES})
list(REMOVE_ITEM REPLAY_SOURCES runtime/src/ps2_main.c
                                runtime/src/ps2_continue.c
                                runtime/src/ps2_lua.c
                                runtime/src/ps2_modapi.c
                                runtime/src/ps2_mod.c
                                runtime/src/ps2_hook.c
                                runtime/src/ps2_jetfix.c
                                runtime/src/ps2_moviefill.c
                                runtime/src/ps2_movie_hook.c
                                runtime/src/ps2_cockpit.c
                                runtime/src/ps2_psm.c
                                runtime/src/ps2_psm_hook.c
                                runtime/src/ps2_patch.c
                                runtime/src/ps2_params.c
                                runtime/src/rn/rn_intent.c
                                runtime/src/rn/rn_fixes.c
                                runtime/src/rn/rn_tap.c)
list(APPEND REPLAY_SOURCES runtime/src/ps2_replay.c)

add_executable(gsreplay ${REPLAY_SOURCES} "${EMB_SHADERS_C}")
target_include_directories(gsreplay PRIVATE runtime/include "${GEN_DIR}"
                                            "${LUA_DIR}"
                                            ${IMGUI_DIR} ${IMGUI_DIR}/backends
                                            ${SDL3_INCLUDE_DIRS}
                                            ${Vulkan_INCLUDE_DIRS})
target_link_directories(gsreplay PRIVATE ${SDL3_LIBRARY_DIRS})
target_link_libraries(gsreplay PRIVATE ${PS2_THREAD_LIBS} m
                                       ${PS2_SDL_LIBS} Vulkan::Vulkan ${PS2_ZLIB})
if(NOT APPLE)
  target_link_options(gsreplay PRIVATE -static-libstdc++ -static-libgcc)
endif()
if(WIN32)
  target_link_libraries(gsreplay PRIVATE winhttp)
endif()
if(PS2_DIAG)
  target_compile_definitions(gsreplay PRIVATE PS2_DIAG=1)
endif()

target_compile_options(gsreplay PRIVATE
    -fno-strict-aliasing -fwrapv
    -Wall -Wextra
    -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)

if(WIN32)
  # the identifiers of Media Foundation, for replacement movies (its functions
  # are looked up while running)
  target_link_libraries(ac5 PRIVATE ole32 uuid mfuuid)
  target_link_libraries(gsreplay PRIVATE ole32 uuid mfuuid)
endif()

add_dependencies(${PS2_GAME} shaders)
add_dependencies(gsreplay shaders)

include(CheckCSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-std=c23")
check_c_source_compiles("
void g(void){}
void f(void){ [[gnu::musttail]] return g(); }
int main(void){ f(); return 0; }" HAVE_MUSTTAIL)
if(NOT HAVE_MUSTTAIL)
  message(WARNING
    "This compiler has no musttail attribute. Cross-function guest loops will "
    "consume stack. GCC 15+ or Clang 13+ is required for a correct build.")
endif()
