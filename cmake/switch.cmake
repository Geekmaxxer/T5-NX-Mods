# ======================================================================
# Nintendo Switch (libnx / devkitA64) build configuration.
#
# Entered from the top-level CMakeLists.txt when NINTENDO_SWITCH is set
# (i.e. configured with $DEVKITPRO/cmake/Switch.cmake as toolchain).
# The KisakBlack target already exists with the full Windows source list;
# here we swap platform sources and apply GCC/AArch64 options.
#
# Switch 2 builds use the same file: configured with the ounce-devkit's
# $DEVKITPRO/libounce/cmake/Switch2.cmake (tools/nx/build-switch2.sh), which
# also sets NINTENDO_SWITCH2. libounce stands in for libnx and the Switch 2
# Mesa SDK for the Switch 1 one under DXVK; KISAK_NX2 marks the code that
# differs.
# ======================================================================

# 1300+ object files exceed the Windows command-line length limit at link
# time; make cmake pass them via @response files.
set(CMAKE_C_USE_RESPONSE_FILE_FOR_OBJECTS 1)
set(CMAKE_CXX_USE_RESPONSE_FILE_FOR_OBJECTS 1)

# Libraries must NOT go through a response file. The devkitA64 tools are MSYS
# programs, so MSYS rewrites POSIX paths in their *command line* into Windows
# ones -- which is the only reason -L/opt/devkitpro/... and
# -specs=/opt/devkitpro/... resolve at all. It does not rewrite the contents of
# an @file, so an absolute /opt/... archive path written there reaches ld
# verbatim and comes back as "cannot find ...: No error". The object list is
# what actually overflows the limit; the library list is a dozen entries and
# is fine on the command line, where it gets translated.
set(CMAKE_C_USE_RESPONSE_FILE_FOR_LIBRARIES 0)
set(CMAKE_CXX_USE_RESPONSE_FILE_FOR_LIBRARIES 0)

# Translate MSYS paths inside Ninja response files for devkitA64.
if(CMAKE_GENERATOR MATCHES "Ninja")
    set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON)
    find_program(NX_LINK_PYTHON python3 HINTS /usr/bin NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    set_property(TARGET ${BIN_NAME} PROPERTY CXX_LINKER_LAUNCHER
        "${NX_LINK_PYTHON};${CMAKE_CURRENT_SOURCE_DIR}/tools/nx/link-horizon.py")
    set_property(TARGET ${BIN_NAME} PROPERTY CXX_COMPILER_LAUNCHER
        "${NX_LINK_PYTHON};${CMAKE_CURRENT_SOURCE_DIR}/tools/nx/link-horizon.py")
    set_property(TARGET ${BIN_NAME} PROPERTY C_COMPILER_LAUNCHER
        "${NX_LINK_PYTHON};${CMAKE_CURRENT_SOURCE_DIR}/tools/nx/link-horizon.py")
endif()

set(NX_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/nx")
option(NX_DXVK "Use native ARM64 DXVK D3D9 with NVK" ON)

file(GLOB NX_SOURCES CONFIGURE_DEPENDS
    "${NX_DIR}/*.cpp"
    "${NX_DIR}/*.c"
    "${NX_DIR}/*.h"
)

if(NX_DXVK)
    list(REMOVE_ITEM NX_SOURCES "${NX_DIR}/nx_d3d9_null.cpp"
        "${NX_DIR}/nx_d3d9_shader.cpp" "${NX_DIR}/nx_gl_mesa20.cpp")
endif()
if(NINTENDO_SWITCH2)
    if(NOT NX_DXVK)
        message(FATAL_ERROR "Switch 2 renders only through DXVK on Mesa NVK: NX_DXVK must be ON")
    endif()
    # SaltyNX is an Atmosphere sysmodule (nx_saltynx.h has the Switch 2 stand-ins).
    list(REMOVE_ITEM NX_SOURCES "${NX_DIR}/nx_saltynx.cpp")
endif()
get_target_property(KB_SOURCES ${BIN_NAME} SOURCES)

# Sources that must not build on Switch (replaced by src/nx/ equivalents).
set(NX_EXCLUDED_SOURCES
    ${TRACY_FILES}                                # profiler: x86/OS-specific, Debug-only on PC
    "${SRC_DIR}/win32/win_mini_dumper.cpp"        # dbghelp minidumps -> nx_platform_stubs
    "${SRC_DIR}/win32/win_splash.cpp"             # splash window -> nx_platform_stubs
    "${SRC_DIR}/win32/win_syscon.cpp"             # Win32 console dialog -> nx_platform_stubs
    "${SRC_DIR}/win32/win_voice.cpp"              # waveIn/mixer voice chat -> nx_platform_stubs
    "${SRC_DIR}/sound/snd_driver_xaudio2.cpp"     # XAudio2 driver -> nx_snd
    "${SRC_DIR}/sound/snd_driver_xaudio2_dsp.cpp" # XAPO DSP effects -> nx_snd
    "${SRC_DIR}/groupvoice/play_dsound.cpp"       # DirectSound playback -> stubs
    "${SRC_DIR}/groupvoice/record_dsound.cpp"     # DirectSound capture -> stubs
    "${SRC_DIR}/vpx/vpx.cpp"                      # VP8 clip encoder -> nx_platform_stubs
)
list(REMOVE_ITEM KB_SOURCES ${NX_EXCLUDED_SOURCES})
list(APPEND KB_SOURCES ${NX_SOURCES})
set_target_properties(${BIN_NAME} PROPERTIES SOURCES "${KB_SOURCES}")

# 64-bit asset layout, zone loader and SDK stand-ins shared with the other
# 64-bit platforms. The null renderer carries its own D3DX entry points.
set(OPENBLOPS_SSE_EMULATION ON)
include("${CMAKE_CURRENT_LIST_DIR}/engine64.cmake")
# Bink through the static FFmpeg below, which exposes its decoders directly.
include("${CMAKE_CURRENT_LIST_DIR}/bink-ffmpeg.cmake")
target_compile_definitions(${BIN_NAME} PUBLIC KISAK_FFMPEG_STATIC_DECODERS)
if(NOT NX_DXVK)
    get_target_property(KB_SOURCES ${BIN_NAME} SOURCES)
    list(REMOVE_ITEM KB_SOURCES "${SRC_DIR}/compat/compat_d3dx9.cpp")
    set_target_properties(${BIN_NAME} PROPERTIES SOURCES "${KB_SOURCES}")
endif()

# ----- Preprocessor defines -----
# NX_SP: build the single-player executable (campaign and Zombies, from the
# OpenBLOPS merge) instead of multiplayer: the same sources with KISAK_SP in
# place of KISAK_MP. Use its own build directory:
#   cmake -S . -B build-nx-sp -DNX_SP=ON
option(NX_SP "Build the single-player / Zombies executable (KISAK_SP)" OFF)
# NX_NRO_NAME is both the .nro file name and the title the homebrew menu shows
# (src/nx/nx_install.h has the same names). The icon is NX_ICON (NRO packaging
# below).
if(NINTENDO_SWITCH2)
    set(NX_NRO_BASE "OpenBLOPS-NX2")
else()
    set(NX_NRO_BASE "OpenBLOPS-NX")
endif()
if(NX_SP)
    set(NX_GAME_MODE KISAK_SP)
    set(NX_NRO_NAME "ZMS-${NX_NRO_BASE}")
else()
    set(NX_GAME_MODE KISAK_MP)
    set(NX_NRO_NAME "${NX_NRO_BASE}-MP")
endif()
target_compile_definitions(${BIN_NAME} PUBLIC
    ${NX_GAME_MODE}
    KISAK_NX
    $<$<BOOL:${NINTENDO_SWITCH2}>:KISAK_NX2>
    $<$<BOOL:${NX_DXVK}>:NX_DXVK>
    # From OpenBLOPS: the online checks in the menu expressions report success,
    # so Play and Combat Training open with no live layer. See
    # src/universal/com_expressions_eval.cpp, above IsSignedIn().
    OPENBLOPS_OFFLINE_MENUS
    _CRT_SECURE_NO_WARNINGS
    $<$<CONFIG:Debug>:_DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)

# ----- Include directories -----
# Compat headers (windows.h, d3d9.h, ...) must be found before anything else.
target_include_directories(${BIN_NAME} BEFORE PUBLIC "${NX_DIR}/compat")
target_include_directories(${BIN_NAME} PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/libs"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/libs/libtomcrypt-1.17/src/headers"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/libs/libtommath-1.0"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/libs/libvpx-1.5.0/include"
)

# ----- Compile options -----
# -fsigned-char        : MSVC/x86 char is signed; AArch64 defaults to unsigned.
# -fno-strict-aliasing : decompiled code type-puns heavily.
# -fwrapv              : rely on wrapping signed overflow like MSVC/x86 in practice.
# -fms-extensions      : anonymous structs/unions and other MSVC-isms.
# -include nx_prefix.h : maps MSVC keywords/intrinsics for every TU.
set(NX_COMMON_FLAGS
    -fsigned-char
    -fno-strict-aliasing
    -fno-math-errno
    -fno-trapping-math
    -fwrapv
    -fms-extensions
    -fvisibility=hidden
    $<$<COMPILE_LANGUAGE:CXX>:-fvisibility-inlines-hidden>
    -fno-semantic-interposition
    -ffunction-sections
    -fdata-sections
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    "SHELL:-include \"${NX_DIR}/compat/nx_prefix.h\""
)
target_compile_options(${BIN_NAME} PRIVATE
    ${NX_COMMON_FLAGS}
)

# Hot CPU/SIMD engine translation units benefit measurably from -O3 vectorization on Cortex-A57.
set(NX_HOT_O3_SOURCES
    "${SRC_DIR}/gfx_d3d/r_model_skin.cpp"
    "${SRC_DIR}/gfx_d3d/r_dobj_skin.cpp"
    "${SRC_DIR}/gfx_d3d/r_dpvs_static.cpp"
    "${SRC_DIR}/gfx_d3d/r_dpvs.cpp"
    "${SRC_DIR}/gfx_d3d/r_model_pose.cpp"
    "${SRC_DIR}/gfx_d3d/r_water.cpp"
    "${SRC_DIR}/gfx_d3d/r_shade.cpp"
    "${SRC_DIR}/gfx_d3d/r_state.cpp"
    "${SRC_DIR}/gfx_d3d/r_draw_staticmodel.cpp"
    "${SRC_DIR}/gfx_d3d/r_draw_bsp.cpp"
    "${SRC_DIR}/gfx_d3d/r_add_bsp.cpp"
    "${SRC_DIR}/gfx_d3d/r_drawsurf.cpp"
    "${SRC_DIR}/gfx_d3d/rb_tess.cpp"
    "${SRC_DIR}/gfx_d3d/rb_light.cpp"
    "${SRC_DIR}/gfx_d3d/r_pointlights.cpp"
    "${SRC_DIR}/gfx_d3d/r_model_lighting.cpp"
    "${SRC_DIR}/xanim/xanim_calc.cpp"
    "${SRC_DIR}/xanim/dobj_skel.cpp"
    "${SRC_DIR}/EffectsCore/fx_sprite.cpp"
    "${SRC_DIR}/EffectsCore/fx_draw.cpp"
    "${SRC_DIR}/EffectsCore/fx_update.cpp"
    "${SRC_DIR}/EffectsCore/fx_update_util.cpp"
    "${SRC_DIR}/EffectsCore/fx_marks.cpp"
    "${SRC_DIR}/EffectsCore/fx_postlight.cpp"
    "${SRC_DIR}/EffectsCore/fx_sort.cpp"
    "${SRC_DIR}/EffectsCore/fx_system.cpp"
    "${SRC_DIR}/EffectsCore/fx_beam.cpp"
    "${SRC_DIR}/EffectsCore/fx_archive.cpp"
    "${SRC_DIR}/EffectsCore/fx_random.cpp"
    "${SRC_DIR}/EffectsCore/fx_shared_guest.cpp"
    "${SRC_DIR}/EffectsCore/fx_unique_handle.cpp"
    "${SRC_DIR}/universal/com_math.cpp"
    "${SRC_DIR}/gfx_d3d/r_meshdata.cpp"
    "${SRC_DIR}/gfx_d3d/r_sprite.cpp"
    "${SRC_DIR}/glass/glass_renderer.cpp"
    "${SRC_DIR}/glass/glass_shard.cpp"
    "${SRC_DIR}/cgame_mp/cg_actors_mp.cpp"
    "${SRC_DIR}/game/actor_physics.cpp"
    "${SRC_DIR}/qcommon/cm_trace.cpp"
    "${NX_DIR}/nx_snd.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tl/jobqueue/jobqueue_all.cpp"
)
foreach(_nx_hot_src IN LISTS NX_HOT_O3_SOURCES)
    if(EXISTS "${_nx_hot_src}")
        set_property(SOURCE "${_nx_hot_src}" APPEND PROPERTY COMPILE_OPTIONS "-O3")
    endif()
endforeach()

# ----- Warning policy: sanitised sources build with warnings on -----
#
# The decompiled tree casts pointers through 32-bit ints in thousands of places.
# On x86 that was lossless; on LP64 every one of them truncates. The compiler
# diagnoses all of them, and -w has been hiding them.
#
# -w cannot be undone by a later flag, so it is applied PER FILE to everything
# that has not been cleaned yet, rather than to the whole target. A file
# graduates by being listed in NX_SANITIZED_SOURCES; from then on it compiles
# with warnings on, and a pointer truncation is a hard error:
#
#   C++  the cast is ill-formed without -fpermissive, so it errors on its own
#        ("cast from 'const char*' to 'int' loses precision")
#   C    -Wpointer-to-int-cast / -Wint-to-pointer-cast are C-only options, so
#        they are requested explicitly as errors
#
# Keep the list additive. Removing a file from it is a regression.
# Closing the LP64 sanitiser class one subsystem at a time.
set(NX_SANITIZED_SOURCES ${NX_SOURCES}
    "${SRC_DIR}/database/db_kbz.cpp"
    "${SRC_DIR}/database/db_kbz_storage.cpp"
    "${SRC_DIR}/compat/compat_d3dx9.cpp"
    "${SRC_DIR}/compat/compat_sdk.cpp"
    "${SRC_DIR}/binklib/bink_ffmpeg.cpp"
    "${SRC_DIR}/binklib/bink_audio.cpp"
)
list(FILTER NX_SANITIZED_SOURCES INCLUDE REGEX "\.(c|cpp)$")

# Graduated decompiled sources, newest last.
list(APPEND NX_SANITIZED_SOURCES
    "${SRC_DIR}/universal/com_expressions_eval.cpp"  # menu expression evaluator
    "${SRC_DIR}/gfx_d3d/r_material.cpp"              # material registry / duplication
    "${SRC_DIR}/gfx_d3d/r_rendercmds.cpp"            # front end: command list, SMP frame toggle
    "${SRC_DIR}/gfx_d3d/rb_backend.cpp"              # back end: render thread, command execution
    "${SRC_DIR}/qcommon/threads.cpp"                 # thread layer, incl. the SMP handoff slot
    "${SRC_DIR}/universal/com_expressions.cpp"       # menu expression parser / RPN compiler
    "${SRC_DIR}/gfx_d3d/rb_postfx.cpp"               # post effects, superflare matrices
    "${SRC_DIR}/gfx_d3d/r_draw_staticmodel.cpp"      # static model draw streams
    "${SRC_DIR}/gfx_d3d/r_add_staticmodel.cpp"       # static model draw stream writer
    "${SRC_DIR}/gfx_d3d/r_light.cpp"                 # light surface callbacks
    "${SRC_DIR}/universal/com_memory.cpp"            # hunk and virtual memory
    "${SRC_DIR}/qcommon/cm_load.cpp"                 # collision map load
    "${SRC_DIR}/clientscript/cscr_compiler.cpp"      # script compiler
    "${SRC_DIR}/clientscript/cscr_parsetree.cpp"     # script parse tree
    "${SRC_DIR}/clientscript/cscr_vm.cpp"            # script VM
    "${SRC_DIR}/clientscript/cscr_animtree.cpp"      # script anim trees
    "${SRC_DIR}/clientscript/cscr_main.cpp"          # script load
)

get_target_property(NX_UNSANITIZED_SOURCES ${BIN_NAME} SOURCES)
list(REMOVE_ITEM NX_UNSANITIZED_SOURCES ${NX_SANITIZED_SOURCES})

foreach(_nx_unsan_src IN LISTS NX_UNSANITIZED_SOURCES)
    set_property(SOURCE "${_nx_unsan_src}" APPEND PROPERTY
        COMPILE_OPTIONS "-w" "-fpermissive" "-Wno-narrowing")
endforeach()

set(NX_SANITIZED_C_SOURCES ${NX_SANITIZED_SOURCES})
list(FILTER NX_SANITIZED_C_SOURCES INCLUDE REGEX "\.c$")
if(NX_SANITIZED_C_SOURCES)
    foreach(_nx_san_c IN LISTS NX_SANITIZED_C_SOURCES)
        set_property(SOURCE "${_nx_san_c}" APPEND PROPERTY
            COMPILE_OPTIONS "-Werror=pointer-to-int-cast" "-Werror=int-to-pointer-cast")
    endforeach()
endif()

# Hot CPU/SIMD engine translation units benefit measurably from -O3 vectorization
# and inlining on Cortex-A57. Applied AFTER the per-file warning policy loop so
# -O3 is never overwritten.
set(NX_HOT_O3_SOURCES
    # Renderer frontend, culling, sorting, skinning, lighting & backend
    "${SRC_DIR}/gfx_d3d/r_model_skin.cpp"
    "${SRC_DIR}/gfx_d3d/r_dobj_skin.cpp"
    "${SRC_DIR}/gfx_d3d/r_dpvs_static.cpp"
    "${SRC_DIR}/gfx_d3d/r_dpvs_sceneent.cpp"
    "${SRC_DIR}/gfx_d3d/r_dpvs_entity.cpp"
    "${SRC_DIR}/gfx_d3d/r_dpvs_dynmodel.cpp"
    "${SRC_DIR}/gfx_d3d/r_dpvs.cpp"
    "${SRC_DIR}/gfx_d3d/r_model_pose.cpp"
    "${SRC_DIR}/gfx_d3d/r_water.cpp"
    "${SRC_DIR}/gfx_d3d/r_water_sim.cpp"
    "${SRC_DIR}/gfx_d3d/r_shade.cpp"
    "${SRC_DIR}/gfx_d3d/r_state.cpp"
    "${SRC_DIR}/gfx_d3d/r_draw_staticmodel.cpp"
    "${SRC_DIR}/gfx_d3d/r_add_staticmodel.cpp"
    "${SRC_DIR}/gfx_d3d/r_draw_bsp.cpp"
    "${SRC_DIR}/gfx_d3d/r_add_bsp.cpp"
    "${SRC_DIR}/gfx_d3d/r_draw_xmodel.cpp"
    "${SRC_DIR}/gfx_d3d/r_draw_lit.cpp"
    "${SRC_DIR}/gfx_d3d/r_drawsurf.cpp"
    "${SRC_DIR}/gfx_d3d/r_primarylights.cpp"
    "${SRC_DIR}/gfx_d3d/r_spotshadow.cpp"
    "${SRC_DIR}/gfx_d3d/r_draw_sunshadow.cpp"
    "${SRC_DIR}/gfx_d3d/r_scene.cpp"
    "${SRC_DIR}/gfx_d3d/r_rendercmds.cpp"
    "${SRC_DIR}/gfx_d3d/r_foliage.cpp"
    "${SRC_DIR}/gfx_d3d/r_font.cpp"
    "${SRC_DIR}/gfx_d3d/r_meshdata.cpp"
    "${SRC_DIR}/gfx_d3d/r_sprite.cpp"
    "${SRC_DIR}/gfx_d3d/r_pointlights.cpp"
    "${SRC_DIR}/gfx_d3d/r_model_lighting.cpp"
    "${SRC_DIR}/gfx_d3d/rb_backend.cpp"
    "${SRC_DIR}/gfx_d3d/rb_shade.cpp"
    "${SRC_DIR}/gfx_d3d/rb_tess.cpp"
    "${SRC_DIR}/gfx_d3d/rb_light.cpp"
    "${SRC_DIR}/gfx_d3d/rb_postfx.cpp"
    "${SRC_DIR}/gfx_d3d/rb_draw3d.cpp"
    "${SRC_DIR}/gfx_d3d/rb_fog.cpp"
    "${SRC_DIR}/gfx_d3d/rb_spotshadow.cpp"
    # EffectsCore & glass
    "${SRC_DIR}/EffectsCore/fx_sprite.cpp"
    "${SRC_DIR}/EffectsCore/fx_draw.cpp"
    "${SRC_DIR}/EffectsCore/fx_update.cpp"
    "${SRC_DIR}/EffectsCore/fx_update_util.cpp"
    "${SRC_DIR}/EffectsCore/fx_marks.cpp"
    "${SRC_DIR}/EffectsCore/fx_postlight.cpp"
    "${SRC_DIR}/EffectsCore/fx_sort.cpp"
    "${SRC_DIR}/EffectsCore/fx_system.cpp"
    "${SRC_DIR}/EffectsCore/fx_beam.cpp"
    "${SRC_DIR}/EffectsCore/fx_archive.cpp"
    "${SRC_DIR}/EffectsCore/fx_random.cpp"
    "${SRC_DIR}/EffectsCore/fx_shared_guest.cpp"
    "${SRC_DIR}/EffectsCore/fx_unique_handle.cpp"
    "${SRC_DIR}/glass/glass_renderer.cpp"
    "${SRC_DIR}/glass/glass_shard.cpp"
    # XAnim, DObj, XModel
    "${SRC_DIR}/xanim/xanim_calc.cpp"
    "${SRC_DIR}/xanim/dobj_skel.cpp"
    "${SRC_DIR}/xanim/dobj_utils.cpp"
    "${SRC_DIR}/xanim/xmodel.cpp"
    # Collision & Physics
    "${SRC_DIR}/qcommon/cm_trace.cpp"
    "${SRC_DIR}/qcommon/cm_tracebox.cpp"
    "${SRC_DIR}/qcommon/cm_mesh.cpp"
    "${SRC_DIR}/qcommon/cm_world.cpp"
    "${SRC_DIR}/physics/phys_constraint_solver_multithreaded.cpp"
    "${SRC_DIR}/physics/phys_broad_phase.cpp"
    "${SRC_DIR}/physics/phys_mem_new.cpp"
    "${SRC_DIR}/physics/phys_util.cpp"
    "${SRC_DIR}/physics/physics_system_internal.cpp"
    "${SRC_DIR}/physics/phys_main.cpp"
    "${SRC_DIR}/ragdoll/ragdoll_controller.cpp"
    # Core math, strings, expressions, UI, script VM, AI, CGame, Snapshots
    "${SRC_DIR}/universal/com_math.cpp"
    "${SRC_DIR}/universal/com_math_anglevectors.cpp"
    "${SRC_DIR}/universal/com_shared.cpp"
    "${SRC_DIR}/universal/q_shared.cpp"
    "${SRC_DIR}/universal/com_expressions_eval.cpp"
    "${SRC_DIR}/ui/ui_shared.cpp"
    "${SRC_DIR}/clientscript/cscr_vm.cpp"
    "${SRC_DIR}/clientscript/cscr_variable.cpp"
    "${SRC_DIR}/clientscript/cscr_stringlist.cpp"
    "${SRC_DIR}/cgame_mp/cg_actors_mp.cpp"
    "${SRC_DIR}/cgame_mp/cg_ents_mp.cpp"
    "${SRC_DIR}/cgame_mp/cg_world.cpp"
    "${SRC_DIR}/game/actor_physics.cpp"
    "${SRC_DIR}/game/actor_navigation.cpp"
    "${SRC_DIR}/game/actor_threat.cpp"
    "${SRC_DIR}/game/actor_senses.cpp"
    "${SRC_DIR}/server_mp/sv_world.cpp"
    "${SRC_DIR}/server_mp/sv_snapshot_mp.cpp"
    "${SRC_DIR}/server_mp/sv_msg_write_mp.cpp"
    "${SRC_DIR}/qcommon/msg_mp.cpp"
    "${SRC_DIR}/qcommon/msg.cpp"
    "${SRC_DIR}/qcommon/huffman.cpp"
    # Sound, Bink, FastFile/KBZ, zlib & JobQueue
    "${NX_DIR}/nx_snd.cpp"
    "${SRC_DIR}/sound/snd.cpp"
    "${SRC_DIR}/sound/snd_bank.cpp"
    "${SRC_DIR}/sound/snd_occlusion.cpp"
    "${SRC_DIR}/sound/snd_utils.cpp"
    "${SRC_DIR}/binklib/bink_ffmpeg.cpp"
    "${SRC_DIR}/database/db_kbz.cpp"
    "${SRC_DIR}/database/db_kbz_storage.cpp"
    "${SRC_DIR}/database/db_registry.cpp"
    "${SRC_DIR}/gfx_d3d/r_image_load_obj.cpp"
    "${SRC_DIR}/zlib/inflate.c"
    "${SRC_DIR}/zlib/inffast.c"
    "${SRC_DIR}/zlib/crc32.c"
    "${SRC_DIR}/zlib/adler32.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/tl/jobqueue/jobqueue_all.cpp"
)
foreach(_nx_hot_src IN LISTS NX_HOT_O3_SOURCES)
    if(EXISTS "${_nx_hot_src}")
        set_property(SOURCE "${_nx_hot_src}" APPEND PROPERTY COMPILE_OPTIONS "-O3")
    endif()
endforeach()

# Selective -fno-wrapv strictly on clean hand-written audio/video/zlib TUs
# (never on decompiled engine TUs that may rely on wrapping signed integer arithmetic).
set(NX_NOWRAPV_SOURCES
    "${SRC_DIR}/binklib/bink_ffmpeg.cpp"
    "${NX_DIR}/nx_snd.cpp"
    "${SRC_DIR}/zlib/inflate.c"
    "${SRC_DIR}/zlib/inffast.c"
    "${SRC_DIR}/zlib/crc32.c"
    "${SRC_DIR}/zlib/adler32.c"
)
foreach(_nx_nw_src IN LISTS NX_NOWRAPV_SOURCES)
    if(EXISTS "${_nx_nw_src}")
        set_property(SOURCE "${_nx_nw_src}" APPEND PROPERTY COMPILE_OPTIONS "-fno-wrapv")
    endif()
endforeach()

list(LENGTH NX_SANITIZED_SOURCES NX_SANITIZED_COUNT)
list(LENGTH NX_UNSANITIZED_SOURCES NX_UNSANITIZED_COUNT)
message(STATUS
    "LP64 warning policy: ${NX_SANITIZED_COUNT} sanitised sources build with "
    "warnings on, ${NX_UNSANITIZED_COUNT} still build with -w")

# ----- Link options / libs -----
target_link_options(${BIN_NAME} PRIVATE
    -Wl,--gc-sections
    # path-normalizing file wrappers (see src/nx/nx_wincompat.cpp)
    -Wl,--wrap=fopen
    -Wl,--wrap=remove
    -Wl,--wrap=rename
)
# Switch 1 debug aid (opt-in): heap growth logging (__wrap__sbrk_r) and
# guard pages after large blocks (__wrap_malloc). Disabled by default in
# Release so 2 MiB Horizon page blocks stay intact (no 4 KiB TLB thrashing).
option(NX_HEAP_GUARDS "Enable Switch 1 guard-page malloc/sbrk wrappers" OFF)
if(NOT NINTENDO_SWITCH2 AND NX_HEAP_GUARDS)
    target_compile_definitions(${BIN_NAME} PUBLIC NX_HEAP_GUARDS)
    target_link_options(${BIN_NAME} PRIVATE
        -Wl,--wrap=_sbrk_r
        -Wl,--wrap=malloc
        -Wl,--wrap=free
        -Wl,--wrap=calloc
        -Wl,--wrap=realloc
    )
endif()

# ----- Renderer -----
set(NX_PORTLIBS "${DEVKITPRO}/portlibs/switch")
if(NOT IS_ABSOLUTE "${NX_PORTLIBS}")
    string(REGEX REPLACE "^([A-Za-z]):[\\/]" "/\\1/" NX_PORTLIBS "${NX_PORTLIBS}")
endif()
target_include_directories(${BIN_NAME} PUBLIC "${NX_PORTLIBS}/include")
target_link_libraries(${BIN_NAME} PRIVATE "${NX_PORTLIBS}/lib/libzstd.a")
if(NX_DXVK)
    set(NX_DXVK_PREBUILT_DIR "" CACHE PATH "Optional native DXVK build shared by SP and MP")
    if(NX_DXVK_PREBUILT_DIR)
        add_library(nx_dxvk_native STATIC IMPORTED)
        set_target_properties(nx_dxvk_native PROPERTIES IMPORTED_LOCATION "${NX_DXVK_PREBUILT_DIR}/libnx_dxvk_native.a")
        add_library(nx_d3d9_bridge STATIC IMPORTED)
        set_target_properties(nx_d3d9_bridge PROPERTIES IMPORTED_LOCATION "${NX_DXVK_PREBUILT_DIR}/libnx_d3d9_bridge.a"
            INTERFACE_LINK_LIBRARIES nx_dxvk_native)
    else()
        include("${CMAKE_CURRENT_LIST_DIR}/dxvk-sarek.cmake")
    endif()
    # Mesa NVK from each console's Horizon Mesa SDK in build-nx/deps. The
    # Switch 2 one also needs zstd, expat and zlib from the Switch 1 portlibs.
    if(NINTENDO_SWITCH2)
        set(NX_MESA_SDK "${CMAKE_SOURCE_DIR}/build-nx/deps/mesa-26.3.1-switch2/opt/devkitpro/portlibs/switch2"
            CACHE PATH "Switch 2 Horizon Mesa 26.3.1 SDK")
    else()
        set(NX_MESA_SDK "${CMAKE_SOURCE_DIR}/build-nx/deps/mesa-26.3.1/opt/devkitpro/portlibs/switch"
            CACHE PATH "Unified Horizon Mesa 26.3.1 SDK")
        # The unified SDK can include the optional CUDA binary importer.
        # The D3D9 renderer does not enable it and devkitPro omits libelf.
        find_library(NX_MESA_LIBELF NAMES elf HINTS "${NX_MESA_SDK}/lib")
        if(NX_MESA_LIBELF)
            set(_VULKAN_SWITCH_ELF_LIBRARY "${NX_MESA_LIBELF}")
        else()
            add_library(nx_mesa_cubin_disabled STATIC "${CMAKE_SOURCE_DIR}/src/nx/dxvk/mesa_cubin_disabled.c")
            set(_VULKAN_SWITCH_ELF_LIBRARY nx_mesa_cubin_disabled)
        endif()
    endif()
    find_package(Vulkan REQUIRED CONFIG PATHS "${NX_MESA_SDK}/lib/cmake/Vulkan" NO_DEFAULT_PATH)
    if(NOT Vulkan_VERSION VERSION_EQUAL "26.3.1")
        message(FATAL_ERROR "Use a Mesa 26.3.1 Horizon SDK for this console, or configure a fresh build directory")
    endif()
    target_link_libraries(${BIN_NAME} PRIVATE nx_d3d9_bridge Vulkan::Vulkan)
    if(NINTENDO_SWITCH2)
        target_link_directories(${BIN_NAME} PRIVATE "${NX_MESA_SDK}/lib" "${NX_PORTLIBS}/lib")
    endif()
    message(STATUS "Renderer: native ARM64 DXVK (Sarek) -> NVK ${Vulkan_VERSION}")
    target_link_options(${BIN_NAME} PRIVATE -Wl,--wrap=pthread_create -Wl,-u,__wrap_pthread_create)
    target_link_options(${BIN_NAME} PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/${NX_NRO_NAME}.map")
else()
# ----- Mesa EGL / OpenGL -----
# For src/nx/nx_d3d9_null.cpp's Clear and Present. Nothing else uses GL yet.
#
# $DEVKITPRO holds "C:/devkitPro" in a Windows-inherited environment, and this
# is an MSYS cmake: it does not treat a drive letter as absolute, so a path
# taken from it is rejected as relative the moment it reaches an imported
# target's INTERFACE_INCLUDE_DIRECTORIES. Convert once, here.
set(NX_PORTLIBS "${DEVKITPRO}/portlibs/switch")
if(NOT IS_ABSOLUTE "${NX_PORTLIBS}")
    string(REGEX REPLACE "^([A-Za-z]):[\\/]" "/\\1/" NX_PORTLIBS "${NX_PORTLIBS}")
endif()
target_include_directories(${BIN_NAME} PUBLIC "${NX_PORTLIBS}/include")

# The link order is deliberately not spelled out here. devkitPro's
# simple_triangle example links `-lglad -lEGL -lglapi -ldrm_nouveau -lnx`, but
# that is the old SDK: this Mesa build (mesa-switch, docs/switch-opengl.rst)
# owns the GPU through src/nouveau/horizon and ships neither glad nor
# switch-libdrm_nouveau. It ships the authoritative order instead, in
# portlibs/switch/lib/cmake/OpenGL/OpenGLConfig.cmake: fifteen archives with a
# circular dependency between libGL, libEGL and the mesa_util set, which
# OpenGL::GL wraps in a --start-group/--end-group rescan. Reproducing that by
# hand would be a worse copy of a file that is already installed.
#
# CONFIG mode is explicit because CMake ships its own FindOpenGL module, which
# would win in module mode and go looking for a system GL that is not here.
#
# One thing has to be worked around. This is the unified SDK, so Zink is
# embedded in libEGL and calls the loaderless NVK entrypoints -- libEGL really
# does need libvulkan. OpenGLConfig then also demands libelf, which NVK's
# nv_cubin.c.o wants. devkitPro packages no switch-libelf, and nothing in
# devkitA64 provides one, so OpenGL::GL cannot be produced here at all.
#
# It is not needed: nv_cubin.c.o is only pulled in by a symbol nothing on the
# EGL/GL path references, verified by linking libvulkan into the group and
# watching every elf_* reference stay away. So opt out of the config's own
# Zink handling -- which is what OPENGL_SWITCH_VULKAN_LIBRARY is for -- and
# put libvulkan into the rescan group directly.
#
# The archive list still comes from the config's own variables rather than
# being retyped here. Only the group membership changes. If a future Mesa does
# reach nv_cubin, the link fails loudly on elf_* rather than silently.
# NX_MESA20_DIR: build against Mesa 20.1 (switch-mesa 20.1.0 + libdrm_nouveau,
# the driver most devkitPro GL ports use) instead of the Mesa 26 set above.
# Point it at the package's portlibs/switch; devkitPro stays untouched:
#   cmake -DNX_MESA20_DIR=C:/Users/.../mesa20-switch-package/portlibs/switch
# 20.1 exports GL through libGLESv2 + libglapi and has no libGL, so the three
# desktop-only calls the renderer makes come from eglGetProcAddress
# (src/nx/nx_gl_mesa20.cpp).
set(NX_MESA20_DIR "" CACHE PATH "Mesa 20.1 portlibs/switch to build against (empty: Mesa 26 from devkitPro)")
if(NX_MESA20_DIR)
    set(NX_MESA20 "${NX_MESA20_DIR}")
    if(NOT IS_ABSOLUTE "${NX_MESA20}")
        string(REGEX REPLACE "^([A-Za-z]):[\\/]" "/\\1/" NX_MESA20 "${NX_MESA20}")
    endif()
    # Ahead of the portlibs include added above, so its GL/EGL headers win.
    target_include_directories(${BIN_NAME} BEFORE PUBLIC "${NX_MESA20}/include")
    target_compile_definitions(${BIN_NAME} PRIVATE NX_MESA20=1)
    # The RESCAN link group comes from Mesa 26's OpenGLConfig.cmake, which is
    # not loaded here; define it for the circular EGL/glapi/drm_nouveau set.
    set(CMAKE_CXX_LINK_GROUP_USING_RESCAN "LINKER:--start-group" "LINKER:--end-group")
    set(CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED TRUE)
    target_link_libraries(${BIN_NAME} PRIVATE
        "$<LINK_GROUP:RESCAN,${NX_MESA20}/lib/libEGL.a,${NX_MESA20}/lib/libGLESv2.a,${NX_MESA20}/lib/libglapi.a,${NX_MESA20}/lib/libdrm_nouveau.a>"
        nx)
    message(STATUS "GL: Mesa 20.1 from ${NX_MESA20}")
else()
set(OPENGL_SWITCH_VULKAN_LIBRARY "")
find_package(OpenGL REQUIRED CONFIG
    PATHS "${NX_PORTLIBS}/lib/cmake/OpenGL" NO_DEFAULT_PATH)

find_library(NX_VULKAN_LIBRARY vulkan
    PATHS "${NX_PORTLIBS}/lib" NO_DEFAULT_PATH REQUIRED)

target_link_libraries(${BIN_NAME} PRIVATE
    "$<LINK_GROUP:RESCAN,${OPENGL_gl_LIBRARY},${OPENGL_egl_LIBRARY},${NX_VULKAN_LIBRARY},${_OPENGL_SWITCH_LIBRARIES}>"
    nx)

endif()
endif()

# FFmpeg supplies WMA, Bink video/audio, and audio resampling.
set(NX_FFMPEG_DIR "${NX_PORTLIBS}" CACHE PATH "FFmpeg SDK directory")
set(NX_FFMPEG_DAV1D "${NX_FFMPEG_DIR}/lib/libdav1d.a" CACHE FILEPATH
    "Optional dav1d library when the FFmpeg SDK was built with AV1 decoding")
target_include_directories(${BIN_NAME} BEFORE PRIVATE "${NX_FFMPEG_DIR}/include")
target_link_libraries(${BIN_NAME} PRIVATE
    "${NX_FFMPEG_DIR}/lib/libavcodec.a"
    "${NX_FFMPEG_DIR}/lib/libswresample.a"
    "${NX_FFMPEG_DIR}/lib/libavutil.a"
    ${NX_FFMPEG_DAV1D}
    nx m)

# ----- NRO packaging -----
set(OPENBLOPS_NX_OUTPUT_DIR "${CMAKE_BINARY_DIR}" CACHE PATH "Directory for the Switch NRO")
file(MAKE_DIRECTORY "${OPENBLOPS_NX_OUTPUT_DIR}")
# nx_create_nro takes no NAME/AUTHOR/VERSION (those belong to the NACP, and
# were ignored here before), so the title goes in through an explicit NACP.
# The version is also the updater's (src/nx/nx_update.cpp): a GitHub release
# whose tag differs from it is offered at start.
set(NX_APP_VERSION "1.2.0")
set_property(SOURCE "${NX_DIR}/nx_update.cpp" APPEND PROPERTY
    COMPILE_DEFINITIONS "NX_APP_VERSION=\"${NX_APP_VERSION}\"")
if(NX_SP)
    if(NINTENDO_SWITCH2)
        set(NX_NACP_NAME "OpenBlops-NX2: ZMSaver")
    else()
        set(NX_NACP_NAME "OpenBlops-NX: ZMSaver")
    endif()
    set(NX_NACP_AUTHOR "HDErick, NaGa, TheGabr0, Joolace, Geekmaxxer")
    set(NX_NACP_VERSION "1.1.0")
else()
    set(NX_NACP_NAME "${NX_NRO_NAME}")
    set(NX_NACP_AUTHOR "HDErick, NaGa, Bap, Joolace")
    set(NX_NACP_VERSION "${NX_APP_VERSION}")
endif()
nx_generate_nacp("${NX_NRO_NAME}.nacp"
    NAME    "${NX_NACP_NAME}"
    AUTHOR  "${NX_NACP_AUTHOR}"
    VERSION "${NX_NACP_VERSION}"
)
# The homebrew menu's icon, a 256x256 JPEG. The repository holds none (no game
# data goes in it); without NX_ICON the NROs carry libnx's default icon.
set(NX_ICON "" CACHE FILEPATH "256x256 JPEG icon for the NROs (empty: libnx's default icon)")
set(NX_NRO_ICON)
if(NX_ICON)
    if(NOT EXISTS "${NX_ICON}")
        message(FATAL_ERROR "NX_ICON '${NX_ICON}' does not exist")
    endif()
    set(NX_NRO_ICON ICON "${NX_ICON}")
endif()
nx_create_nro(${BIN_NAME}
    OUTPUT  "${OPENBLOPS_NX_OUTPUT_DIR}/${NX_NRO_NAME}.nro"
    NACP    "${NX_NRO_NAME}.nacp"
    ${NX_NRO_ICON}
)
