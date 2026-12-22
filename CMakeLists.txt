cmake_minimum_required(VERSION 3.20)
project(ysp LANGUAGES C CXX)

# Consumers: add_subdirectory(ysp), then link the group whose headers the
# program includes:
#   ysp::core     rt, timeline, table, json, pack
#   ysp::methods  stair, quest, aep, trials, dataset
#   ysp::devices  serial, parallel, input, response, sig, box, device, rigfile, net, eye, dpx
#   ysp::rig      screen, gfx, color, outline, rdk, video, audio
# or ysp::ysp, all four. Each group carries the include path, the groups its
# headers include, and what an IMPLEMENTATION translation unit needs to link,
# so that a program pays only for the headers it uses: a methods-only program
# does not link setupapi or SDL3.
find_package(Threads REQUIRED)
set(YSP_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)

# pthreads for ysp/rt.h's workers on POSIX. libm on Linux, where a C driver
# does not get it for free: the timeline's easings and the table's parsing
# call into it already, so every group gets it from here.
add_library(ysp_core INTERFACE)
add_library(ysp::core ALIAS ysp_core)
target_include_directories(ysp_core INTERFACE ${YSP_INCLUDE_DIR})
target_link_libraries(ysp_core INTERFACE Threads::Threads $<$<PLATFORM_ID:Linux>:m>)

# ysp/quest.h and ysp/aep.h include ysp/rt.h for their opt-in async layer, and
# ysp/trials.h includes ysp/table.h.
add_library(ysp_methods INTERFACE)
add_library(ysp::methods ALIAS ysp_methods)
target_include_directories(ysp_methods INTERFACE ${YSP_INCLUDE_DIR})
target_link_libraries(ysp_methods INTERFACE ysp::core)

# The transports include ysp/rt.h; setupapi is serial-port enumeration; dl
# is ysp/net.h loading liblsl and ysp/eye.h libeyelink_core at run time;
# ws2_32 is ysp/eye.h's Pupil sockets (MinGW ignores its #pragma comment).
add_library(ysp_devices INTERFACE)
add_library(ysp::devices ALIAS ysp_devices)
target_include_directories(ysp_devices INTERFACE ${YSP_INCLUDE_DIR})
target_link_libraries(ysp_devices INTERFACE ysp::core $<$<PLATFORM_ID:Windows>:setupapi> $<$<PLATFORM_ID:Windows>:ws2_32>
                      ${CMAKE_DL_LIBS})

# ysp/screen.h includes ysp/input.h. dl because ysp/gfx.h's headless
# presenter loads libEGL with dlopen on POSIX, as miniaudio loads its
# backends. SDL3, miniaudio and pl_mpeg come from ysp_link_rig_deps below.
add_library(ysp_rig INTERFACE)
add_library(ysp::rig ALIAS ysp_rig)
target_include_directories(ysp_rig INTERFACE ${YSP_INCLUDE_DIR})
target_link_libraries(ysp_rig INTERFACE ysp::core ysp::devices ${CMAKE_DL_LIBS})

# The union, so consumers from before the groups keep working.
add_library(ysp INTERFACE)
add_library(ysp::ysp ALIAS ysp)
target_link_libraries(ysp INTERFACE ysp::core ysp::methods ysp::devices ysp::rig)

# The rig's optional dependencies are linked when they are there and skipped
# when not: YSCR_NO_SDL, YAU_NO_MINIAUDIO and YVID_NO_PL_MPEG build the
# headers without them, and only the consumer knows which of those it wants.
# A consumer finds SDL3 and sets YSP_MINIAUDIO_DIR or YSP_PL_MPEG_DIR before
# add_subdirectory(ysp); this project's own build calls it after its search.
function(ysp_link_rig_deps sdl_hint)
    if(TARGET SDL3::SDL3)
        target_link_libraries(ysp_rig INTERFACE SDL3::SDL3)
    else()
        message(STATUS "ysp::rig: SDL3 not found, so it does not link it; ${sdl_hint}")
    endif()
    if(YSP_MINIAUDIO_DIR AND EXISTS ${YSP_MINIAUDIO_DIR}/miniaudio.h)
        add_library(ysp_miniaudio INTERFACE)
        add_library(ysp::miniaudio ALIAS ysp_miniaudio)
        target_include_directories(ysp_miniaudio INTERFACE ${YSP_MINIAUDIO_DIR})
        target_link_libraries(ysp_miniaudio INTERFACE ${CMAKE_DL_LIBS})
        target_link_libraries(ysp_rig INTERFACE ysp::miniaudio)
    endif()
    if(YSP_PL_MPEG_DIR AND EXISTS ${YSP_PL_MPEG_DIR}/pl_mpeg.h)
        add_library(ysp_pl_mpeg INTERFACE)
        add_library(ysp::pl_mpeg ALIAS ysp_pl_mpeg)
        target_include_directories(ysp_pl_mpeg INTERFACE ${YSP_PL_MPEG_DIR})
        target_link_libraries(ysp_rig INTERFACE ysp::pl_mpeg)
    endif()
endfunction()

# ysp/video.h's FFmpeg backend (Linux): H.264 and HEVC in MP4. Off by default.
# It needs FFmpeg's headers to compile and links nothing: the libraries are
# loaded at run time (docs/video.md, "Linux"), and a build without this option
# has no FFmpeg in it at all.
option(YSP_VIDEO_FFMPEG "ysp/video.h: FFmpeg backend on Linux; needs libavformat, libavcodec and libavutil headers" OFF)
if(YSP_VIDEO_FFMPEG)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "YSP_VIDEO_FFMPEG is for Linux; Media Foundation decodes MP4 on Windows")
    endif()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(YSP_LIBAV REQUIRED libavformat libavcodec libavutil)
    target_compile_definitions(ysp_rig INTERFACE YVID_FFMPEG)
    target_include_directories(ysp_rig SYSTEM INTERFACE ${YSP_LIBAV_INCLUDE_DIRS})
endif()

# Nothing below applies when ysp is pulled in as a subproject.
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    ysp_link_rig_deps("call find_package(SDL3) before add_subdirectory(ysp)")
    return()
endif()

option(YSP_BUILD_EXAMPLES "Build the programs in examples/" ON)
option(YSP_BUILD_TESTS    "Build the compile checks in tests/compile/" ON)
# Off by default and never added to ctest: a loopback test needs two device
# names that are wired together, which CI does not have.
option(YSP_BUILD_LOOPBACK "Build the loopback tests in tests/loopback/ (needs hardware)" OFF)
# Off by default because it downloads Tracy: builds ysp/rt.h's compile check
# with YRT_TRACY against the real TracyC.h, so the macro mapping is checked
# against Tracy itself and not against a copy of it.
option(YSP_TRACY_CHECK "Fetch Tracy and build the YRT_TRACY compile check" OFF)
# Off by default: profiling (docs/player.md, "How-to: profile a run"). The
# player and the examples get ysp/rt.h's instrumentation macros: YSP_TRACY
# fetches Tracy v0.14.1 (as YSP_TRACY_CHECK does, one fetch) and links
# TracyClient, on demand; YSP_TRACE_RING puts the zones in a trace ring that
# the player's --profile writes out. One mode a program (ysp/rt.h, THE MODE).
option(YSP_TRACY "Build the player and the examples with YRT_TRACY (fetches Tracy)" OFF)
option(YSP_TRACE_RING "Build the player and the examples with YRT_TRACE_RING" OFF)
if(YSP_TRACY AND YSP_TRACE_RING)
    message(FATAL_ERROR "YSP_TRACY and YSP_TRACE_RING: one instrumentation mode a program (ysp/rt.h)")
endif()
set_property(GLOBAL PROPERTY YSP_PROFILED_TARGETS "")
# A target of the player or the examples: the mode's defines now, Tracy's
# library once it is fetched (the end of this file).
function(ysp_profiled target)
    if(YSP_TRACE_RING)
        target_compile_definitions(${target} PRIVATE YRT_TRACE_RING)
    elseif(YSP_TRACY)
        target_compile_definitions(${target} PRIVATE YRT_TRACY TRACY_ENABLE TRACY_ON_DEMAND)
        set_property(GLOBAL APPEND PROPERTY YSP_PROFILED_TARGETS ${target})
    endif()
endfunction()
# Off by default: text layout for the pack tool and the player (pack/, the
# vendored Skribidi and HarfBuzz in third_party/, examples/layout/gfx_layout.c and
# tests/layout/). About 8 MB of sources that no header needs.
option(YSP_BUILD_LAYOUT "Build the layout library (pack/, third_party/), its test and gfx_layout" OFF)
# Off by default: the pack tool (pack/pack_tool.c, the ypak CLI, tests/pack/).
# It needs lodepng, stb_image, pl_mpeg and libsamplerate in third_party/ (tools/vendor_pack.py fetches them).
# With YSP_BUILD_LAYOUT also ON it builds glyph runs; without, it is the core
# tool, which refuses them and builds every other kind to the same bytes, so
# a pack of tables, sounds and images does not need HarfBuzz. ysp/pack.h
# itself is a header in the list below and needs neither.
option(YSP_BUILD_PACK "Build the pack tool library, ypak and its tests (glyph runs need YSP_BUILD_LAYOUT)" OFF)
option(YSP_BUILD_PLAYER "Build the player (docs/player.md); needs YSP_BUILD_PACK for its test packs" OFF)
# Off by default: the experiment designer (docs/designer.md): its core and
# tests always, its window when SDL3, GL ES and Dear ImGui
# (tools/vendor_designer.py) are there.
option(YSP_BUILD_DESIGNER "Build the designer (docs/designer.md); needs YSP_BUILD_PLAYER, YSP_BUILD_PACK and YSP_BUILD_LAYOUT" OFF)
# Off by default: the designer's UI tests on the Dear ImGui Test Engine, which
# has its own license, not MIT (docs/designer.md, "UI tests with the Test
# Engine"). Nothing else needs it; tools/vendor_designer.py --test-engine
# fetches it.
option(YSP_DESIGNER_TEST_ENGINE "Build test_designer_te on the Dear ImGui Test Engine (own license: docs/designer.md)" OFF)

# ysp/screen.h needs SDL3 (3.2 or later). Without it only its SDL-free test is
# built; point SDL3_DIR at an SDL3 CMake package to build the rest. ANGLE is
# loaded at run time, so the build never needs it; YSP_ANGLE_DIR only copies
# libEGL.dll and libGLESv2.dll beside the programs that open a window.
find_package(SDL3 3.2 CONFIG QUIET)
set(YSP_ANGLE_DIR "" CACHE PATH "ANGLE's libEGL.dll and libGLESv2.dll, copied beside the ysp/screen.h programs")

# ysp/audio.h needs miniaudio.h (0.11.25, one file). YSP_MINIAUDIO_DIR names a
# directory that holds it; else YSP_FETCH_MINIAUDIO downloads the pinned file,
# checked by its hash. Off by default because it downloads, as
# YSP_TRACY_CHECK is; CI turns it on. Without either, only ysp/audio.h's
# miniaudio-free test is built.
set(YSP_MINIAUDIO_DIR "" CACHE PATH "Directory with miniaudio.h for ysp/audio.h")
option(YSP_FETCH_MINIAUDIO "Download miniaudio.h 0.11.25 for ysp/audio.h" OFF)
if(NOT YSP_MINIAUDIO_DIR AND YSP_FETCH_MINIAUDIO)
    include(FetchContent)
    FetchContent_Declare(miniaudio
        URL      https://raw.githubusercontent.com/mackron/miniaudio/0.11.25/miniaudio.h
        URL_HASH SHA256=ac7af4de748b7e26b777f37e01cee313a308a7296a3eb080e2906b320cc55c89
        DOWNLOAD_NO_EXTRACT TRUE)
    FetchContent_MakeAvailable(miniaudio)
    set(YSP_MINIAUDIO_DIR ${miniaudio_SOURCE_DIR})
endif()

# ysp/video.h decodes MPEG-1 with pl_mpeg.h (one MIT file). It has no release
# tags, so the pin is a commit and the file's SHA-256. YSP_PL_MPEG_DIR names a
# directory that holds it; else YSP_FETCH_PL_MPEG downloads it, and qoi.h,
# which ysp/video.h's test compares its own QOI encoder with. Off by default
# because it downloads; CI turns it on. Without it ysp/video.h builds with
# YVID_NO_PL_MPEG: frame sequences only.
set(YSP_PL_MPEG_DIR "" CACHE PATH "Directory with pl_mpeg.h for ysp/video.h")
option(YSP_FETCH_PL_MPEG "Download pl_mpeg.h (c871f2b) and qoi.h (ffb2d2c) for ysp/video.h" OFF)
if(NOT YSP_PL_MPEG_DIR AND YSP_FETCH_PL_MPEG)
    include(FetchContent)
    FetchContent_Declare(pl_mpeg
        URL      https://raw.githubusercontent.com/phoboslab/pl_mpeg/c871f2be022ece7ef4f64230b4fb8e1fb9eb6023/pl_mpeg.h
        URL_HASH SHA256=3a8cb30c83c2a1147719c30fe0c8b93da2987aa43140077c575b39aaa75fc2c9
        DOWNLOAD_NO_EXTRACT TRUE)
    FetchContent_Declare(qoi
        URL      https://raw.githubusercontent.com/phoboslab/qoi/ffb2d2cb74a1de60819b21b939f7209aa53e91c1/qoi.h
        URL_HASH SHA256=7de6fca1a285b1c20d38f2723dec8b774eb9f144edb9710800a95feeea09375a
        DOWNLOAD_NO_EXTRACT TRUE)
    FetchContent_MakeAvailable(pl_mpeg qoi)
    set(YSP_PL_MPEG_DIR ${pl_mpeg_SOURCE_DIR})
    set(YSP_QOI_DIR ${qoi_SOURCE_DIR})
endif()

ysp_link_rig_deps("set SDL3_DIR")
if(NOT TARGET ysp::miniaudio)
    message(STATUS "ysp/audio.h: miniaudio.h not found; set YSP_MINIAUDIO_DIR or YSP_FETCH_MINIAUDIO=ON")
endif()
if(NOT TARGET ysp::pl_mpeg)
    message(STATUS "ysp/video.h: pl_mpeg.h not found, so no MPEG-1; set YSP_PL_MPEG_DIR or YSP_FETCH_PL_MPEG=ON")
endif()

# --- library registry ---------------------------------------------------------
# This list is the single source for what gets built. To add ysp/<name>.h:
# append <name>, set its macro prefix, its ysp:: group (the consumer block at
# the top, which its programs link), the platforms it supports, and whether
# it has a Y<X>_NO_THREADS build. Compile checks come from
# tests/compile/<name>.{c,cpp} and examples from examples/<name>/*.c (built
# as <name>_<file>), both found by name and gated by platform. The transport headers include ysp/rt.h,
# which the include path above resolves from include/, so the
# compiler's own header dependencies rebuild every target after a ysp/rt.h
# edit. rt comes first so its compile checks run before its dependents'.
# The list's order, which is not the link groups': the transports (rt,
# parallel, serial), the adaptive methods (stair, quest, aep), tables and the
# trial sequencer (table, trials), the timeline (timeline) and color (color),
# then the rig headers.
# A header with a tests/adapt/<name>_test.c gets that self-checking
# program registered with ctest too, and one with YSP_ASYNC_<name> ON gets
# the compile check and that test built a second time with
# Y<X>_ASYNC defined, which is the opt-in layer that pulls in ysp/rt.h.
set(YSP_LIBS rt parallel serial stair quest aep table json experiment pack trials dataset timeline input response sig box device rigfile net eye dpx color rdk outline screen audio gfx video)

# Examples that sit in the folder of the header they mainly show but need
# another header's build: path, program name (the file's own name, kept from
# the flat layout), and the library whose loop builds it with its group and
# dependencies ("-": built by its own block below). Every other example is
# examples/<lib>/<file>.c, built as <lib>_<file>.
set(YSP_EXAMPLES_ACROSS
    rdk/gfx_rdk.c              gfx
    rdk/gfx_rdk_bench.c        gfx
    timeline/gfx_trial.c       gfx
    layout/gfx_layout.c        -
    response/trial_keyboard.c  -
    response/trial_same_different.c -
    response/trial_srt.c       -
    response/trial_adjustment.c -
    response/trial_mouse_tracking.c -
    response/trial_posner.c    -
    response/trial_visuomotor.c -
    response/trial_copying.c -
    response/trial_audio_keyboard.c -
    response/trial_stop_signal.c -
    response/trial_timed_response.c -
    response/trial_2afc_adaptive.c -
    rdk/trial_rdk.c            -
    response/trial_stroop.c    -
    timeline/trial_sternberg.c -
    device/trial_eeg_triggers.c -
    timeline/trial_scanner_sync.c -
    gfx/gamma_null.c           -
    pack/trial_images.c        -
    pack/trial_images_assets.c -
    device/photodiode_check.c  -
    device/response_lag.c      -
    net/labstreamer_flip.c     -
    audio/av_sync.c            -
    response/trial_two_keyboards.c -
    response/trial_bimanual.c  -
    video/trial_movie.c        -
    video/soundtrack.c         -
    color/patch.c              -
    eye/mouse_gaze.c           -
    eye/trial_fixation_check.c -
    layout/trial_instructions.c -
    eye/webcam.c               -)

set(YSP_PREFIX_rt          YRT)
set(YSP_GROUP_rt           core)
set(YSP_PLATFORMS_rt       Windows Linux Darwin)
set(YSP_THREADS_rt         ON)

set(YSP_PREFIX_parallel    YPAR)
set(YSP_GROUP_parallel     devices)
set(YSP_PLATFORMS_parallel Windows Linux)
set(YSP_THREADS_parallel   ON)

set(YSP_PREFIX_serial      YSER)
set(YSP_GROUP_serial       devices)
set(YSP_PLATFORMS_serial   Windows Linux Darwin)
set(YSP_THREADS_serial     ON)

# The adaptive-method headers are pure computation: every platform, no
# worker thread, so no NO_THREADS variant. quest and aep have an opt-in async
# layer on ysp/rt.h's pump, which YSP_ASYNC_<name> builds as a second variant.
set(YSP_PREFIX_stair       YST)
set(YSP_GROUP_stair        methods)
set(YSP_PLATFORMS_stair    Windows Linux Darwin)
set(YSP_THREADS_stair      OFF)

set(YSP_PREFIX_quest       YQST)
set(YSP_GROUP_quest        methods)
set(YSP_PLATFORMS_quest    Windows Linux Darwin)
set(YSP_THREADS_quest      OFF)
set(YSP_ASYNC_quest        ON)

set(YSP_PREFIX_aep         YAEP)
set(YSP_GROUP_aep          methods)
set(YSP_PLATFORMS_aep      Windows Linux Darwin)
set(YSP_THREADS_aep        OFF)
set(YSP_ASYNC_aep          ON)

# Typed tables (CSV and the pack's table block) include nothing; ysp/trials.h
# and later ysp/timeline.h and the pack tool read tables through it.
set(YSP_PREFIX_table       YTB)
set(YSP_GROUP_table        core)
set(YSP_PLATFORMS_table    Windows Linux Darwin)
set(YSP_THREADS_table      OFF)

# The strict JSON reader and canonical writer includes nothing; the pack
# tool and ysp/rigfile.h read and write JSON through it.
set(YSP_PREFIX_json        YJS)
set(YSP_GROUP_json         core)
set(YSP_PLATFORMS_json     Windows Linux Darwin)
set(YSP_THREADS_json       OFF)

# The experiment definition loader (docs/experiment.md) reads a definition
# through ysp/json.h and includes nothing else.
set(YSP_PREFIX_experiment  YEXP)
set(YSP_GROUP_experiment   core)
set(YSP_PLATFORMS_experiment Windows Linux Darwin)
set(YSP_THREADS_experiment OFF)

# The pack reader includes nothing; it maps files through the OS (kernel32 on
# Windows, mmap on POSIX), which every program links already.
set(YSP_PREFIX_pack        YPAK)
set(YSP_GROUP_pack         core)
set(YSP_PLATFORMS_pack     Windows Linux Darwin)
set(YSP_THREADS_pack       OFF)

# The trial sequencer requires ysp/table.h beside it (its implementation
# includes ysp/table.h's, as ysp/gfx.h's does ysp/color.h's), and nothing else.
set(YSP_PREFIX_trials      YTR)
set(YSP_GROUP_trials       methods)
set(YSP_PLATFORMS_trials   Windows Linux Darwin)
set(YSP_THREADS_trials     OFF)

# The session data set (docs/experiment_format.md D9) writes its tables
# through ysp/trials.h and session.json through ysp/json.h, so it sits with
# the trial sequencer. Folders and renames are the OS's (kernel32, libc).
set(YSP_PREFIX_dataset     YDS)
set(YSP_GROUP_dataset      methods)
set(YSP_PLATFORMS_dataset  Windows Linux Darwin)
set(YSP_THREADS_dataset    OFF)

# The input event: types and inline adapters only, nothing to link. Its test
# reads ysp/screen.h's raw mouse struct and needs none of its deps.
set(YSP_PREFIX_input       YIN)
set(YSP_GROUP_input        devices)
set(YSP_PLATFORMS_input    Windows Linux Darwin)
set(YSP_THREADS_input      OFF)

# The response collector requires ysp/input.h beside it and nothing else;
# its test reads the structs of ysp/screen.h, ysp/audio.h and ysp/timeline.h
# and needs none of their deps.
set(YSP_PREFIX_response    YRSP)
set(YSP_GROUP_response     devices)
set(YSP_PLATFORMS_response Windows Linux Darwin)
set(YSP_THREADS_response   OFF)

# The signal path requires ysp/input.h and nothing else: pure computation
# on the caller's arena, so every platform and no thread.
set(YSP_PREFIX_sig         YSIG)
set(YSP_GROUP_sig          devices)
set(YSP_PLATFORMS_sig      Windows Linux Darwin)
set(YSP_THREADS_sig        OFF)

# Box protocols are pure (decoders and query bytes, no I/O). The device
# layer runs them on reader threads over ysp/serial.h; it has no
# NO_THREADS variant, because manual mode (ydev_poll) is its threadless form.
set(YSP_PREFIX_box         YBOX)
set(YSP_GROUP_box          devices)
set(YSP_PLATFORMS_box      Windows Linux Darwin)
set(YSP_THREADS_box        OFF)

set(YSP_PREFIX_device      YDEV)
set(YSP_GROUP_device       devices)
set(YSP_PLATFORMS_device   Windows Linux Darwin)
set(YSP_THREADS_device     OFF)

# The rig profile sits on the device layer (roles, families, keys) and
# ysp/json.h. ysp/device.h has no NO_THREADS build, so this has none either.
set(YSP_PREFIX_rigfile     YRIG)
set(YSP_GROUP_rigfile      devices)
set(YSP_PLATFORMS_rigfile  Windows Linux Darwin)
set(YSP_THREADS_rigfile    OFF)

# LSL loads liblsl at run time, so it builds and its test runs without it.
# Manual mode (ynet_inlet_poll) is its threadless form.
set(YSP_PREFIX_net         YNET)
set(YSP_GROUP_net          devices)
set(YSP_PLATFORMS_net      Windows Linux Darwin)
set(YSP_THREADS_net        OFF)

# Eye trackers: the vendor library loads at run time, so it builds and its
# test (on a fake libeyelink_core) runs without the vendor's kit. Manual
# mode (yeye_poll) is its threadless form.
set(YSP_PREFIX_eye         YEYE)
set(YSP_GROUP_eye          devices)
set(YSP_PLATFORMS_eye      Windows Linux Darwin)
set(YSP_THREADS_eye        OFF)

# VPixx glue loads libdpx at run time, so it builds and its test runs
# without it. Manual mode (ydpx_poll) is its threadless form.
set(YSP_PREFIX_dpx         YDPX)
set(YSP_GROUP_dpx          devices)
set(YSP_PLATFORMS_dpx      Windows Linux Darwin)
set(YSP_THREADS_dpx        OFF)

# The timeline includes nothing either; it takes times as arguments.
set(YSP_PREFIX_timeline    YTL)
set(YSP_GROUP_timeline     core)
set(YSP_PLATFORMS_timeline Windows Linux Darwin)
set(YSP_THREADS_timeline   OFF)

# The color header is pure computation too: calibration, conversions, gamut.
set(YSP_PREFIX_color       YCOL)
set(YSP_GROUP_color        rig)
set(YSP_PLATFORMS_color    Windows Linux Darwin)
set(YSP_THREADS_color      OFF)

# Random dot kinematograms: pure computation on integers, nothing included.
# Its examples/rdk/bench.c runs on the CPU; examples/rdk/gfx_rdk*.c draw
# through gfx (YSP_EXAMPLES_ACROSS).
set(YSP_PREFIX_rdk         YRDK)
set(YSP_GROUP_rdk          rig)
set(YSP_PLATFORMS_rdk      Windows Linux Darwin)
set(YSP_THREADS_rdk        OFF)

# The outline builder is pure computation: fonts, paths, strokes, exact
# alpha and curve sets. Its test includes ysp/gfx.h (no SDL) for the curve
# set check only; examples/outline/bench.c uses ysp/rt.h's clock.
set(YSP_PREFIX_outline     YOL)
set(YSP_GROUP_outline      rig)
set(YSP_PLATFORMS_outline  Windows Linux Darwin)
set(YSP_THREADS_outline    OFF)

# The display header is the one with an external dependency. YSP_DEPS_<name>
# lists the targets its compile checks and examples need, which ysp::rig
# links when they exist; when one is missing, only its tests/adapt test
# (which must need none of them) is built.
set(YSP_PREFIX_screen      YSCR)
set(YSP_GROUP_screen       rig)
set(YSP_PLATFORMS_screen   Windows Linux Darwin)
set(YSP_THREADS_screen     OFF)
set(YSP_DEPS_screen        SDL3::SDL3)

# The audio header's one dependency is miniaudio.h, a header (see above).
set(YSP_PREFIX_audio       YAU)
set(YSP_GROUP_audio        rig)
set(YSP_PLATFORMS_audio    Windows Linux Darwin)
set(YSP_THREADS_audio      OFF)
set(YSP_DEPS_audio         ysp::miniaudio)

# The stimulus header sits on ysp/screen.h, so it needs what that needs. Its
# test builds without SDL and finds a GL ES 3.0 renderer at run time.
set(YSP_PREFIX_gfx         YGFX)
set(YSP_GROUP_gfx          rig)
set(YSP_PLATFORMS_gfx      Windows Linux Darwin)
set(YSP_THREADS_gfx        OFF)
set(YSP_DEPS_gfx           SDL3::SDL3)

# The video header sits on ysp/gfx.h and ysp/timeline.h; pl_mpeg is optional
# (see above and the block after the loop). Its test needs neither SDL3 nor
# pl_mpeg.
set(YSP_PREFIX_video       YVID)
set(YSP_GROUP_video        rig)
set(YSP_PLATFORMS_video    Windows Linux Darwin)
set(YSP_THREADS_video      OFF)
set(YSP_DEPS_video         SDL3::SDL3)

# -Wfloat-conversion: every time is int64_t ns, so seconds passed where ns
# go (ytl_wait(&q, 0.5)) must not compile quietly; MSVC's /W4 has C4244.
if(MSVC)
    set(YSP_WARNINGS /W4 /WX)
else()
    set(YSP_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wfloat-conversion -Werror)
endif()

# ysp_add_program(<target> <src> <group>...): the groups are those of the
# headers the program includes. A program links them and nothing more, as a
# consumer would, so a library missing from a group fails that group's own
# programs instead of hiding behind the union.
function(ysp_add_program target src)
    if(NOT ARGN)
        message(FATAL_ERROR "ysp_add_program(${target}): name its ysp:: group")
    endif()
    add_executable(${target} ${src})
    foreach(group IN LISTS ARGN)
        target_link_libraries(${target} PRIVATE ysp::${group})
    endforeach()
    target_compile_options(${target} PRIVATE ${YSP_WARNINGS})
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    if(src MATCHES "examples/|player")
        ysp_profiled(${target})
    endif()
    # The rig's programs may open a window, so they get the run-time DLLs
    # beside them. The tests among them use neither, which costs a copy.
    if("rig" IN_LIST ARGN)
        if(WIN32 AND TARGET SDL3::SDL3-shared)
            add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:SDL3::SDL3-shared> $<TARGET_FILE_DIR:${target}>)
        endif()
        if(WIN32 AND YSP_ANGLE_DIR)
            add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${YSP_ANGLE_DIR}/libEGL.dll ${YSP_ANGLE_DIR}/libGLESv2.dll $<TARGET_FILE_DIR:${target}>)
        endif()
    endif()
endfunction()

if(YSP_BUILD_TESTS)
    enable_testing()
endif()

foreach(lib IN LISTS YSP_LIBS)
    if(NOT CMAKE_SYSTEM_NAME IN_LIST YSP_PLATFORMS_${lib})
        message(STATUS "ysp/${lib}.h: not supported on ${CMAKE_SYSTEM_NAME}, skipped")
        continue()
    endif()
    set(deps_ok TRUE)
    foreach(dep IN LISTS YSP_DEPS_${lib})
        if(NOT TARGET ${dep})
            set(deps_ok FALSE)
        endif()
    endforeach()
    if(NOT deps_ok)
        message(STATUS "ysp/${lib}.h: ${YSP_DEPS_${lib}} not found; only its tests/adapt test is built")
    endif()
    set(group ${YSP_GROUP_${lib}})
    if(NOT group)
        message(FATAL_ERROR "ysp/${lib}.h: set YSP_GROUP_${lib}")
    endif()

    # --- compile checks: every header must build clean as C11, as C++17, and
    #     (when it has threading) with it disabled.
    if(YSP_BUILD_TESTS AND deps_ok)
        set(variants c cxx)
        ysp_add_program(compile_${lib}_c   tests/compile/${lib}.c   ${group})
        ysp_add_program(compile_${lib}_cxx tests/compile/${lib}.cpp ${group})
        if(YSP_THREADS_${lib})
            ysp_add_program(compile_${lib}_nothreads tests/compile/${lib}.c ${group})
            target_compile_definitions(compile_${lib}_nothreads PRIVATE ${YSP_PREFIX_${lib}}_NO_THREADS)
            list(APPEND variants nothreads)
        endif()
        foreach(variant IN LISTS variants)
            add_test(NAME compile_${lib}_${variant} COMMAND compile_${lib}_${variant})
        endforeach()
        # Extra checks named tests/compile/<lib>_<what>.cpp (screen_com.cpp
        # checks the COM declarations against the Windows SDK).
        file(GLOB lib_extra_checks CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile/${lib}_*.cpp)
        foreach(src IN LISTS lib_extra_checks)
            get_filename_component(name ${src} NAME_WE)
            ysp_add_program(compile_${name} ${src} ${group})
            add_test(NAME compile_${name} COMMAND compile_${name})
        endforeach()
        # ysp/timeline.h's op table macros are designated initializers,
        # which C++ has from C++20 on; g++ warns about every field they
        # leave out, though zero is the default.
        if(TARGET compile_timeline_ops)
            set_target_properties(compile_timeline_ops PROPERTIES CXX_STANDARD 20)
            if(NOT MSVC)
                target_compile_options(compile_timeline_ops PRIVATE -Wno-missing-field-initializers)
            endif()
        endif()
        # ysp/color.h's value macros (YCOL_DKL(...)) are the same kind.
        if(TARGET compile_color_macros)
            set_target_properties(compile_color_macros PROPERTIES CXX_STANDARD 20)
            if(NOT MSVC)
                target_compile_options(compile_color_macros PRIVATE -Wno-missing-field-initializers)
            endif()
        endif()
        # ysp/audio.h with miniaudio's ALSA or PulseAudio backend left out,
        # and with its Linux-only code (YAU__LINUX) compiled out: each must
        # build clean and run.
        if(lib STREQUAL "audio" AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET ysp::miniaudio)
            foreach(v noalsa nopulse notlinux)
                ysp_add_program(compile_audio_${v} tests/compile/audio.c ${group})
                add_test(NAME compile_audio_${v} COMMAND compile_audio_${v})
            endforeach()
            target_compile_definitions(compile_audio_noalsa PRIVATE MA_NO_ALSA)
            target_compile_definitions(compile_audio_nopulse PRIVATE MA_NO_PULSEAUDIO)
            # miniaudio 0.11.25's own: only its PulseAudio backend calls
            # ma_device__on_notification_rerouted
            if(NOT MSVC)
                target_compile_options(compile_audio_nopulse PRIVATE -Wno-unused-function)
            endif()
            target_compile_definitions(compile_audio_notlinux PRIVATE YAU__LINUX=0)
        endif()
        # ysp/outline.h's desc structs set by designated initializers.
        if(TARGET compile_outline_desc)
            set_target_properties(compile_outline_desc PROPERTIES CXX_STANDARD 20)
            if(NOT MSVC)
                target_compile_options(compile_outline_desc PRIVATE -Wno-missing-field-initializers)
            endif()
        endif()
    endif()

    # --- verification tests: tests/adapt/<lib>_test.c is self-checking
    #     (exit 0 on pass) and needs no hardware, so ctest runs it, and the
    #     sanitizer job in CI runs it instrumented.
    if(YSP_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/adapt/${lib}_test.c)
        ysp_add_program(test_${lib} tests/adapt/${lib}_test.c ${group})
        add_test(NAME test_${lib} COMMAND test_${lib})
        if(YSP_ASYNC_${lib})
            ysp_add_program(compile_${lib}_async tests/compile/${lib}.c ${group})
            target_compile_definitions(compile_${lib}_async PRIVATE ${YSP_PREFIX_${lib}}_ASYNC)
            add_test(NAME compile_${lib}_async COMMAND compile_${lib}_async)
            ysp_add_program(test_${lib}_async tests/adapt/${lib}_test.c ${group})
            target_compile_definitions(test_${lib}_async PRIVATE ${YSP_PREFIX_${lib}}_ASYNC)
            add_test(NAME test_${lib}_async COMMAND test_${lib}_async)
        endif()
    endif()

    # --- loopback tests: tests/loopback/<lib>_loopback.c, run by hand with
    #     the device names of a wired pair. Built, never registered with ctest.
    if(YSP_BUILD_LOOPBACK AND deps_ok AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/loopback/${lib}_loopback.c)
        ysp_add_program(${lib}_loopback tests/loopback/${lib}_loopback.c ${group})
    endif()

    # --- examples: examples/<lib>/<file>.c, one program each, <lib>_<file>;
    #     and the YSP_EXAMPLES_ACROSS this library builds, under their own name.
    if(YSP_BUILD_EXAMPLES AND deps_ok)
        file(GLOB lib_examples CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/examples/${lib}/*.c)
        foreach(src IN LISTS lib_examples)
            get_filename_component(name ${src} NAME_WE)
            if(NOT "${lib}/${name}.c" IN_LIST YSP_EXAMPLES_ACROSS)
                ysp_add_program(${lib}_${name} ${src} ${group})
            endif()
        endforeach()
        set(across ${YSP_EXAMPLES_ACROSS})
        while(across)
            list(POP_FRONT across path owner)
            if(owner STREQUAL lib)
                get_filename_component(name ${path} NAME_WE)
                ysp_add_program(${name} examples/${path} ${group})
            endif()
        endwhile()
    endif()
endforeach()

# The audio loopback test opens WASAPI's loopback capture itself.
if(TARGET audio_loopback AND WIN32)
    target_link_libraries(audio_loopback PRIVATE ole32)
endif()
# The WASAPI period probe calls IAudioClient3 itself, not through miniaudio.
if(TARGET audio_wasapi_periods AND WIN32)
    target_link_libraries(audio_wasapi_periods PRIVATE ole32)
endif()
# The loop examples set the endpoints' volume and mute for an acoustic run.
foreach(_t audio_loopback_latency audio_first_sound audio_voice_rt)
    if(TARGET ${_t} AND WIN32)
        target_link_libraries(${_t} PRIVATE ole32)
    endif()
endforeach()

# ysp/net.h loads liblsl at run time and never links it. tools/vendor_lsl.py
# fetches a pinned release for the tests into third_party/liblsl/<platform>/.
# With it: the loopback test loads that copy by default, and
# tests/compile/lsl_abi.cpp checks the header's declarations against its
# lsl_c.h. Without it only the fake-liblsl unit test runs.
set(YSP_LSL_DIR "" CACHE PATH "liblsl for ysp/net.h's tests: the folder with lsl.dll or liblsl.so and lsl_c.h")
if(NOT YSP_LSL_DIR)
    if(WIN32)
        set(_lsl_plat win_amd64)
    else()
        set(_lsl_plat noble_amd64)
        if(EXISTS /etc/os-release)
            file(READ /etc/os-release _lsl_rel)
            if(_lsl_rel MATCHES "VERSION_CODENAME=jammy")
                set(_lsl_plat jammy_amd64)
            endif()
        endif()
    endif()
    set(YSP_LSL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/liblsl/${_lsl_plat})
endif()
if(WIN32)
    set(_lsl_lib ${YSP_LSL_DIR}/lsl.dll)
elseif(APPLE)
    set(_lsl_lib ${YSP_LSL_DIR}/liblsl.dylib)
else()
    set(_lsl_lib ${YSP_LSL_DIR}/liblsl.so)
endif()
if(EXISTS ${_lsl_lib} AND EXISTS ${YSP_LSL_DIR}/lsl_c.h)
    if(TARGET net_loopback)
        target_compile_definitions(net_loopback PRIVATE YNET_LOOPBACK_LIB="${_lsl_lib}")
    endif()
    if(YSP_BUILD_TESTS)
        ysp_add_program(compile_lsl_abi tests/compile/lsl_abi.cpp devices)
        target_include_directories(compile_lsl_abi SYSTEM PRIVATE ${YSP_LSL_DIR})
        add_test(NAME compile_lsl_abi COMMAND compile_lsl_abi)
    endif()
    message(STATUS "ysp/net.h: tests use liblsl at ${_lsl_lib}")
elseif(APPLE)
    # tools/vendor_lsl.py has no macOS archive the standard library unpacks
    # (see ci.yml), so do not point at it.
    message(STATUS "ysp/net.h: no liblsl.dylib in ${YSP_LSL_DIR}, so only the fake-liblsl unit test runs; "
                   "set YSP_LSL_DIR to a folder with liblsl.dylib and lsl_c.h")
elseif(CMAKE_SYSTEM_NAME IN_LIST YSP_PLATFORMS_net)
    message(STATUS "ysp/net.h: no liblsl in ${YSP_LSL_DIR}, so only the fake-liblsl unit test runs; "
                   "fetch it with: uv run --no-project python tools/vendor_lsl.py --write")
endif()

# ysp/device.h's match keys: a rig profile's key is the pattern, so
# ydev_key_match() reads untrusted input. Self-driven
# (tests/fuzz/device_key_fuzz.c: device_key_fuzz N [seed]); the seeds are a test.
if(YSP_BUILD_TESTS AND TARGET test_device)
    ysp_add_program(device_key_fuzz tests/fuzz/device_key_fuzz.c devices)
    target_compile_definitions(device_key_fuzz PRIVATE YSP_FUZZ_SELF)
    add_test(NAME device_key_fuzz_seeds COMMAND device_key_fuzz 0)
endif()

# ysp/device.h's parallel transport: its match key on each platform
# (v0.7.0). It needs ysp/parallel.h, which builds on Windows and Linux only.
if(YSP_BUILD_TESTS AND TARGET test_device AND TARGET test_parallel)
    ysp_add_program(test_device_parallel tests/adapt/device_parallel_test.c devices)
    add_test(NAME test_device_parallel COMMAND test_device_parallel)
endif()

# ysp/net.h's match keys: a rig profile's key is the pattern, a stream's
# fields come from the network, and the predicate goes to every outlet.
# Self-driven (tests/fuzz/net_key_fuzz.c: net_key_fuzz N [seed]); the seeds
# are a test.
if(YSP_BUILD_TESTS AND TARGET test_net)
    ysp_add_program(net_key_fuzz tests/fuzz/net_key_fuzz.c devices)
    target_compile_definitions(net_key_fuzz PRIVATE YSP_FUZZ_SELF)
    add_test(NAME net_key_fuzz_seeds COMMAND net_key_fuzz 0)
endif()

# ysp/eye.h: test_eye loads a fake libeyelink_core, built here, through the
# header's real loader. With the EyeLink Developers Kit (libeyelink_core and
# its headers; YSP_EYELINK_DIR for a kit outside the default paths) the
# real library's simulation test runs too, and tests/compile/eyelink_abi.cpp
# checks the header's declarations against the kit's.
if(TARGET test_eye)
    add_library(eye_fake_eyelink SHARED tests/adapt/eye_fake_eyelink.c)
    target_include_directories(eye_fake_eyelink PRIVATE ${YSP_INCLUDE_DIR})
    set_target_properties(eye_fake_eyelink PROPERTIES C_VISIBILITY_PRESET hidden PREFIX "")
    if(NOT MSVC)
        target_compile_options(eye_fake_eyelink PRIVATE ${YSP_WARNINGS})
    endif()
    add_dependencies(test_eye eye_fake_eyelink)
    target_compile_definitions(test_eye PRIVATE YEYE_TEST_FAKE="$<TARGET_FILE:eye_fake_eyelink>")
    ysp_add_program(compile_eye_c99 tests/compile/eye.c devices)
    set_target_properties(compile_eye_c99 PROPERTIES C_STANDARD 99)
    add_test(NAME compile_eye_c99 COMMAND compile_eye_c99)
    # The Pupil backends: the decoders and writers (test_eye_pupil), and the
    # public API against tests/eye's Python mocks of Capture and the Neon
    # Companion app (test_eye_pupil_mocks: uv, Python 3.12 and pyzmq, else it
    # skips; about 25 s on loopback).
    ysp_add_program(test_eye_pupil tests/adapt/eye_pupil_test.c devices)
    add_test(NAME test_eye_pupil COMMAND test_eye_pupil)
    # ysp/rigfile.h's eye glue into a real yeye_open() (the fake compiled in).
    ysp_add_program(test_rigfile_eye tests/adapt/rigfile_eye_test.c devices)
    add_test(NAME test_rigfile_eye COMMAND test_rigfile_eye)
    add_test(NAME test_eye_pupil_mocks COMMAND test_eye_pupil live)
    set_tests_properties(test_eye_pupil_mocks PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900
        ENVIRONMENT "YEYE_PUPIL_TESTS=${PROJECT_SOURCE_DIR}/tests/eye;YEYE_PUPIL_WORK=${CMAKE_CURRENT_BINARY_DIR}/eye_pupil_work")
    # Their network parsers, self-driven (tests/fuzz/eye_fuzz.c: eye_fuzz N
    # [seed]). Its seeds alone, with no mutation, are a test.
    ysp_add_program(eye_fuzz tests/fuzz/eye_fuzz.c devices)
    target_compile_definitions(eye_fuzz PRIVATE YSP_FUZZ_SELF)
    add_test(NAME eye_fuzz_seeds COMMAND eye_fuzz 0)
    # The mouse emulation backend: a test clock for exact times, then real
    # threads (about 10 s); its feed and knobs fuzzed the same way.
    ysp_add_program(test_eye_mouse tests/adapt/eye_mouse_test.c devices)
    add_test(NAME test_eye_mouse COMMAND test_eye_mouse)
    ysp_add_program(eye_mouse_fuzz tests/fuzz/eye_mouse_fuzz.c devices)
    target_compile_definitions(eye_mouse_fuzz PRIVATE YSP_FUZZ_SELF)
    add_test(NAME eye_mouse_fuzz_seeds COMMAND eye_mouse_fuzz 0)
    # The webcam backend (tests/adapt/eye_cam_test.c). The fixtures and the
    # crop.ts differential need tools/vendor_eye_cam.py --write --test-data,
    # and the differential needs Node 22.6 or later; without them they skip.
    ysp_add_program(test_eye_cam tests/adapt/eye_cam_test.c devices)
    target_compile_definitions(test_eye_cam PRIVATE
        YEYE_CAM_DATA="${PROJECT_SOURCE_DIR}/third_party/eye_cam/testdata"
        YEYE_CAM_SCRIPTS="${PROJECT_SOURCE_DIR}/tests/eye")
    add_test(NAME test_eye_cam COMMAND test_eye_cam unit)
    add_test(NAME test_eye_cam_fixtures COMMAND test_eye_cam fixtures)
    add_test(NAME test_eye_cam_node COMMAND test_eye_cam node)
    add_test(NAME test_eye_cam_api COMMAND test_eye_cam api)
    # Its frame, landmark and model-output paths, self-driven
    # (tests/fuzz/eye_cam_fuzz.c: eye_cam_fuzz N [seed]); the seeds are a test.
    ysp_add_program(eye_cam_fuzz tests/fuzz/eye_cam_fuzz.c devices)
    target_compile_definitions(eye_cam_fuzz PRIVATE YSP_FUZZ_SELF)
    add_test(NAME eye_cam_fuzz_seeds COMMAND eye_cam_fuzz 0)
    # ONNX Runtime and the models from tools/vendor_eye_cam.py --write: the
    # embedding and the face pipeline against Python's and MediaPipe's
    # outputs (tests/eye/cam_reference.py writes them). Skips (77) without
    # the runtime, the models, the test data or the references.
    if(WIN32)
        set(_ort_plat win_x64)
        set(_ort_lib onnxruntime.dll)
    elseif(APPLE)
        set(_ort_plat osx_arm64)
        set(_ort_lib libonnxruntime.dylib)
    else()
        set(_ort_plat linux_x64)
        set(_ort_lib libonnxruntime.so)
    endif()
    set(_ort_dir ${PROJECT_SOURCE_DIR}/third_party/onnxruntime/${_ort_plat})
    target_compile_definitions(test_eye_cam PRIVATE
        YEYE_CAM_ORT="${_ort_dir}/${_ort_lib}"
        YEYE_CAM_MODELS="${PROJECT_SOURCE_DIR}/third_party/eye_cam/models")
    add_test(NAME test_eye_cam_ort COMMAND test_eye_cam ort)
    set_tests_properties(test_eye_cam_fixtures test_eye_cam_node test_eye_cam_ort test_eye_cam_api PROPERTIES
        SKIP_RETURN_CODE 77)
    set_tests_properties(test_eye_cam_ort test_eye_cam_api PROPERTIES TIMEOUT 600)
    # tests/compile/onnxruntime_abi.cpp checks the OrtApi slots ysp/eye.h
    # calls against the vendored header (C++17, as the header needs).
    if(EXISTS ${_ort_dir}/onnxruntime_c_api.h)
        ysp_add_program(compile_onnxruntime_abi tests/compile/onnxruntime_abi.cpp devices)
        target_include_directories(compile_onnxruntime_abi SYSTEM PRIVATE ${_ort_dir})
        set_target_properties(compile_onnxruntime_abi PROPERTIES CXX_STANDARD 17)
        add_test(NAME compile_onnxruntime_abi COMMAND compile_onnxruntime_abi)
    endif()
endif()
set(YSP_EYELINK_DIR "" CACHE PATH "EyeLink Developers Kit for ysp/eye.h's tests: a folder with libeyelink_core and include/EyeLink")
if(YSP_BUILD_TESTS AND CMAKE_SYSTEM_NAME IN_LIST YSP_PLATFORMS_eye)
    find_library(YSP_EYELINK_LIB NAMES eyelink_core eyelink_core64
                 HINTS ${YSP_EYELINK_DIR} ${YSP_EYELINK_DIR}/lib "C:/Program Files (x86)/SR Research/EyeLink/libs/x64")
    find_path(YSP_EYELINK_INCLUDE_DIR core_expt.h
              HINTS ${YSP_EYELINK_DIR}/include ${YSP_EYELINK_DIR}/include/EyeLink
                    "C:/Program Files (x86)/SR Research/EyeLink/Includes/eyelink"
              PATH_SUFFIXES EyeLink)
    if(YSP_EYELINK_LIB)
        ysp_add_program(test_eye_sdk tests/adapt/eye_sdk_test.c devices)
        add_test(NAME test_eye_sdk COMMAND test_eye_sdk)
        set_tests_properties(test_eye_sdk PROPERTIES SKIP_RETURN_CODE 77)
        # A failed connect closed and the library's thread gone (127.0.0.2,
        # no tracker): about 8 s, two of the library's connect time-outs.
        add_test(NAME test_eye_sdk_noconnect COMMAND test_eye_sdk --failed-connect)
        set_tests_properties(test_eye_sdk_noconnect PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
        # on Windows find_library finds the import library; the header's own
        # search finds the DLL there
        if(NOT WIN32)
            set_tests_properties(test_eye_sdk test_eye_sdk_noconnect PROPERTIES
                ENVIRONMENT "YSP_EYELINK_PATH=${YSP_EYELINK_LIB}")
        endif()
        message(STATUS "ysp/eye.h: the simulation test uses ${YSP_EYELINK_LIB}")
    endif()
    if(YSP_EYELINK_INCLUDE_DIR)
        ysp_add_program(compile_eyelink_abi tests/compile/eyelink_abi.cpp devices)
        target_include_directories(compile_eyelink_abi SYSTEM PRIVATE ${YSP_EYELINK_INCLUDE_DIR})
        add_test(NAME compile_eyelink_abi COMMAND compile_eyelink_abi)
    endif()
endif()

# ysp/input.h and ysp/response.h with SDL3: their tests again with the SDL
# adapter (SDL's headers only, nothing linked), and the examples of
# YSP_EXAMPLES_ACROSS whose groups are their own: the response trials (on
# ysp/gfx.h and the methods) and the photodiode check (a device and a
# screen).
if(TARGET SDL3::Headers AND YSP_BUILD_TESTS)
    ysp_add_program(test_response_sdl tests/adapt/response_test.c devices)
    target_compile_definitions(test_response_sdl PRIVATE YRSP_TEST_SDL)
    target_link_libraries(test_response_sdl PRIVATE SDL3::Headers)
    add_test(NAME test_response_sdl COMMAND test_response_sdl)
    ysp_add_program(test_input_sdl tests/adapt/input_test.c devices)
    target_compile_definitions(test_input_sdl PRIVATE YIN_TEST_SDL)
    target_link_libraries(test_input_sdl PRIVATE SDL3::Headers)
    add_test(NAME test_input_sdl COMMAND test_input_sdl)
endif()
# ysp/screen.h's GLX_OML backend on an X display: self-checking, but it needs
# an X session with Mesa and takes the screen for about 6 s, so it is built
# and run by hand (and by the glx- mutants), never registered with ctest.
if(TARGET SDL3::SDL3 AND YSP_BUILD_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ysp_add_program(test_screen_glx tests/adapt/screen_glx_test.c rig)
endif()
# ysp/audio.h's PulseAudio position source on a running sound server: 10 s
# of silence, so by hand (and by the pulse- mutants), not ctest.
if(TARGET ysp::miniaudio AND YSP_BUILD_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ysp_add_program(test_audio_pulse tests/adapt/audio_pulse_test.c rig)
    # ALSA exclusive on hw:0,0 (YAU_ALSA_TEST_DEVICE); AUTO suspends the
    # card's PulseAudio sinks and sources when they hold it: by hand and by
    # the alsa- mutants
    ysp_add_program(test_audio_alsa tests/adapt/audio_alsa_test.c rig)
    # capture: hw:0,0's input (about 50 s), and PulseAudio's record stream
    # through the default sink's monitor (about 15 s)
    ysp_add_program(test_audio_alsa_capture tests/adapt/audio_alsa_capture_test.c rig)
    ysp_add_program(test_audio_pulse_capture tests/adapt/audio_pulse_capture_test.c rig)
endif()
# ysp/screen.h's window thread on real windows (WINDOW THREAD): built with
# the tests and not registered with ctest, because it needs a display; run
# by hand and by tests/mutate/screen.toml's window test. Windows only: elsewhere
# it says so and returns 0.
if(TARGET SDL3::SDL3 AND YSP_BUILD_TESTS)
    ysp_add_program(test_screen_window tests/adapt/screen_window_test.c rig)
    # ysp/eye.h's SDL3 camera glue (the webcam backend)
    ysp_add_program(compile_eye_sdl_camera tests/compile/eye_sdl_camera.c rig devices)
    add_test(NAME compile_eye_sdl_camera COMMAND compile_eye_sdl_camera)
    # ysp/screen.h's display ids across starts of SDL's video (DISPLAY
    # IDS): SDL's dummy video driver, so no display is needed. Built
    # everywhere; a ctest on Linux only, the one platform it ran on (an
    # open on the dummy driver was not run on Windows or macOS)
    ysp_add_program(test_screen_displays tests/adapt/screen_displays_test.c rig)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME test_screen_displays COMMAND test_screen_displays)
    endif()
endif()
# ysp/screen.h's METAL backend on a real window: macOS, built and not
# registered with ctest, because it needs a window server session and
# ANGLE (YSCR_ANGLE_DIR); run by hand and by tests/mutate/screen.toml's
# Metal mutants.
if(TARGET SDL3::SDL3 AND YSP_BUILD_TESTS AND APPLE)
    ysp_add_program(test_screen_metal tests/adapt/screen_metal_test.c rig)
    # the input case posts keys and clicks (CoreGraphics) and reads
    # NSEvent.timestamp through a monitor of its own (a Block, libobjc)
    target_compile_options(test_screen_metal PRIVATE -fblocks)
    target_link_libraries(test_screen_metal PRIVATE "-framework ApplicationServices" objc)
endif()
# ysp/experiment.h's corpus (the definitions and their golden dumps) stays in
# the source tree; its C99 floor gets its own check, since every other
# program builds as C11.
if(YSP_BUILD_TESTS AND TEST test_experiment)
    set_tests_properties(test_experiment compile_experiment_test PROPERTIES
        ENVIRONMENT "YEXP_CORPUS=${CMAKE_CURRENT_SOURCE_DIR}/tests/experiment")
    ysp_add_program(compile_experiment_c99 tests/compile/experiment.c core)
    set_target_properties(compile_experiment_c99 PROPERTIES C_STANDARD 99)
    add_test(NAME compile_experiment_c99 COMMAND compile_experiment_c99)
endif()

# ysp/dpx.h: the fake libdpx as a shared library, whole and without
# DPxGetNanoTime, for test_dpx's loader part; and the C99 floor.
if(YSP_BUILD_TESTS AND TARGET test_dpx)
    foreach(fake dpx_fake dpx_fake_missing)
        add_library(${fake} MODULE tests/adapt/dpx_fake_lib.c)
        target_compile_options(${fake} PRIVATE ${YSP_WARNINGS})
        set_target_properties(${fake} PROPERTIES PREFIX "" C_STANDARD 11 C_STANDARD_REQUIRED ON
            C_EXTENSIONS OFF C_VISIBILITY_PRESET hidden)
    endforeach()
    target_compile_definitions(dpx_fake_missing PRIVATE YDPXFAKE_OMIT_NANOTIME)
    add_dependencies(test_dpx dpx_fake dpx_fake_missing)
    set(_dpx_env "YDPX_FAKE_LIB=$<TARGET_FILE:dpx_fake>;YDPX_FAKE_MISSING=$<TARGET_FILE:dpx_fake_missing>")
    # glibc: a host library with one of the fake's symbols, for the
    # RTLD_DEEPBIND check (dpx.h v0.1.3); interposable calls in the fake
    # even where the compiler's default is not
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_library(dpx_host MODULE tests/adapt/dpx_host_lib.c)
        set_target_properties(dpx_host PROPERTIES PREFIX "")
        target_compile_options(dpx_fake PRIVATE -fsemantic-interposition)
        add_dependencies(test_dpx dpx_host)
        string(APPEND _dpx_env ";YDPX_HOST_LIB=$<TARGET_FILE:dpx_host>")
    endif()
    set_tests_properties(test_dpx PROPERTIES ENVIRONMENT "${_dpx_env}")
    ysp_add_program(compile_dpx_c99 tests/compile/dpx.c devices)
    set_target_properties(compile_dpx_c99 PROPERTIES C_STANDARD 99)
    add_test(NAME compile_dpx_c99 COMMAND compile_dpx_c99)
endif()

# Every header's parameter table against the one row shape (name, type,
# min, max, def, unit, doc, values; docs/experiment_format.md, G6): one
# program that includes them all, as the player's loader will, without
# SDL, miniaudio or pl_mpeg.
if(YSP_BUILD_TESTS)
    ysp_add_program(test_param_tables tests/adapt/param_tables_test.c core methods devices rig)
    add_test(NAME test_param_tables COMMAND test_param_tables)
    # ysp/timeline.h's op tables, periodic segments and slot reads,
    # self-driven (tests/fuzz/timeline_fuzz.c: timeline_fuzz N [seed]); the
    # seeds alone are a test.
    ysp_add_program(timeline_fuzz tests/fuzz/timeline_fuzz.c core)
    target_compile_definitions(timeline_fuzz PRIVATE YSP_FUZZ_SELF)
    add_test(NAME timeline_fuzz_seeds COMMAND timeline_fuzz 0)
    # ysp/experiment.h's table of defaults against the headers it came from.
    ysp_add_program(test_experiment_tables tests/adapt/experiment_tables_test.c core methods devices rig)
    add_test(NAME test_experiment_tables COMMAND test_experiment_tables)
    # ysp/sig.h's arm in the past and late input: the reviewer's oracle and
    # spec cases, written from docs/sig.md ("An arm in the past: the
    # semantics", "Late input"). The oracle in late mode 4 with A's checks
    # and the reviewer's switches of 2026-11-15 (R1, the tie, disarm_at and
    # exit shapes, the horizons), at 3,000 cases and a fixed seed, with the
    # late generator on and off;
    # it passes on the two targets of "Exactness"
    # (sig_arm_ref_check.cmake). The run at scale is in docs/sig.md.
    # Upper bounds at the fixed seed (M4, 2026-11-16): the run plus 1 %
    # rounded up. Rebased for sig.h 0.8.0 (2026-12-15; late: wrong 1,387,
    # right cases with a count 717, counts 2,793; late_off: 1,069, 1,047,
    # 4,279; feed_n: 451, 226, 851): the oracle sets a hysteresis on
    # detects with holds, and 0.8.0's hold band changes the cases it makes
    # (more made groups). The same header with the band off gives 0.7.2's
    # late_off run exactly (1,059, 1,013, 4,063). Before: the run at
    # 2fbd646 (late: 1,403, 711, 2,817; late_off: 1,059, 1,013, 4,063;
    # feed_n: 466, 218, 808). Every run sets SIG_ORACLE_BARCOUNT_KEY=1: the oracle's R
    # gives B a raw mouse's count from before the last barrier by the
    # header's rule (a reset's or recenter's origin is its key in R; H1,
    # docs/sig.md "Per device"), so no wrong case is left with no count.
    # ysig_disarm_at(): the reviewer's hand-derived cases, and the 0.7.0
    # header with a zeroed window as the second B (in the same file).
    # test_sig_arm_ref is built with YSIG_DEBUG_LATE_HINT (sig.h 0.8.1):
    # each scan that starts at the late hint is checked against the whole
    # scan, and a difference aborts.
    ysp_add_program(test_sig_arm_spec tests/adapt/sig_arm_spec_cases.c core)
    target_compile_definitions(test_sig_arm_spec PRIVATE SIG_ARM_REF_SPEC=1 SIG_SPEC_R1=1 SIG_SPEC_X1=1)
    add_test(NAME test_sig_arm_spec COMMAND test_sig_arm_spec)
    ysp_add_program(test_sig_disarm_at tests/adapt/sig_disarm_at_cases.c core)
    target_compile_definitions(test_sig_disarm_at PRIVATE SIG_HAS_LATE_VOIDED=1 SIG_SPEC_R1=1 SIG_SPEC_X1=1)
    add_test(NAME test_sig_disarm_at COMMAND test_sig_disarm_at)
    ysp_add_program(test_sig_arm_ref tests/adapt/sig_arm_ref.c core)
    target_compile_definitions(test_sig_arm_ref PRIVATE YSIG_DEBUG_LATE_HINT SIG_ARM_REF_SPEC=1 SIG_HAS_UNV=1 SIG_HAS_LATE=1 SIG_HAS_LATE_VOIDED=1
                               SIG_HAS_DISARM_AT=1 SIG_HAS_DETECTED_TO=1 SIG_HAS_DERIVED_TO=1)
    add_test(NAME test_sig_arm_ref_late COMMAND ${CMAKE_COMMAND} -DPROG=$<TARGET_FILE:test_sig_arm_ref>
             -DWRONG_MAX=1401 -DFLAGGED_MAX=725 -DCOUNTS_MAX=2821
             -DCASES=3000 -DSEED=20261115 "-DENV=SIG_ORACLE_R1=1;SIG_ORACLE_GEN_TIE=1;SIG_ORACLE_GEN_DISARM_AT=1;SIG_ORACLE_GEN_EXIT=1;SIG_ORACLE_DAX=1;SIG_ORACLE_GEN_DRAIN_TO=1;SIG_ORACLE_DERIVED_TO=1;SIG_ORACLE_LATE=4;SIG_ORACLE_LATE_A=1;SIG_ORACLE_P2STRICT=1;SIG_ORACLE_PRED=1;SIG_ORACLE_BARCOUNT_KEY=1"
             -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/adapt/sig_arm_ref_check.cmake)
    add_test(NAME test_sig_arm_ref_late_off COMMAND ${CMAKE_COMMAND} -DPROG=$<TARGET_FILE:test_sig_arm_ref>
             -DWRONG_MAX=1080 -DFLAGGED_MAX=1058 -DCOUNTS_MAX=4322
             -DCASES=3000 -DSEED=20261115 "-DENV=SIG_ORACLE_R1=1;SIG_ORACLE_GEN_TIE=1;SIG_ORACLE_GEN_DISARM_AT=1;SIG_ORACLE_GEN_EXIT=1;SIG_ORACLE_DAX=1;SIG_ORACLE_GEN_DRAIN_TO=1;SIG_ORACLE_DERIVED_TO=1;SIG_ORACLE_LATE=4;SIG_ORACLE_LATE_A=1;SIG_ORACLE_P2STRICT=1;SIG_ORACLE_PRED=1;SIG_ORACLE_BARCOUNT_KEY=1;SIG_ORACLE_OFF=l"
             -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/adapt/sig_arm_ref_check.cmake)
    # ysig_feed_n() against ysig_feed() (the oracle's SIG_ORACLE_FEEDN mode;
    # format 3.11 rule 4, DECIDED 2026-11-15)
    add_test(NAME test_sig_arm_ref_feed_n COMMAND ${CMAKE_COMMAND} -DPROG=$<TARGET_FILE:test_sig_arm_ref>
             -DWRONG_MAX=456 -DFLAGGED_MAX=229 -DCOUNTS_MAX=860
             -DCASES=1000 -DSEED=20261115 -DFEEDN=1 "-DENV=SIG_ORACLE_R1=1;SIG_ORACLE_GEN_TIE=1;SIG_ORACLE_GEN_DISARM_AT=1;SIG_ORACLE_GEN_EXIT=1;SIG_ORACLE_DAX=1;SIG_ORACLE_GEN_DRAIN_TO=1;SIG_ORACLE_DERIVED_TO=1;SIG_ORACLE_LATE=4;SIG_ORACLE_LATE_A=1;SIG_ORACLE_P2STRICT=1;SIG_ORACLE_PRED=1;SIG_ORACLE_BARCOUNT_KEY=1;SIG_ORACLE_FEEDN=1"
             -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/adapt/sig_arm_ref_check.cmake)
    # The past-groups generator (SIG_ORACLE_PAST_GROUPS=1: past groups as
    # often as the others, as the player makes them) with the predicate's
    # target (SIG_ORACLE_PRED_TARGET=1), read from the oracle's own lines:
    # a B-cannot case missed, a wrong case with no count, or a flagged group
    # with no arm_unverified or late_unverified fails it (V2SIG10)
    add_test(NAME test_sig_arm_ref_past COMMAND ${CMAKE_COMMAND} -E env SIG_ORACLE_CASES=1000 SIG_ORACLE_SEED=20261115
             SIG_ORACLE_R1=1 SIG_ORACLE_GEN_TIE=1 SIG_ORACLE_GEN_DISARM_AT=1 SIG_ORACLE_GEN_EXIT=1 SIG_ORACLE_DAX=1 SIG_ORACLE_GEN_DRAIN_TO=1
             SIG_ORACLE_DERIVED_TO=1 SIG_ORACLE_LATE=4 SIG_ORACLE_LATE_A=1 SIG_ORACLE_P2STRICT=1 SIG_ORACLE_PRED=1
             SIG_ORACLE_PAST_GROUPS=1 SIG_ORACLE_PRED_TARGET=1 SIG_ORACLE_BARCOUNT_KEY=1 $<TARGET_FILE:test_sig_arm_ref>)
    set_tests_properties(test_sig_arm_ref_past PROPERTIES
             PASS_REGULAR_EXPRESSION "with no arm_unverified or late_unverified: 0[^0-9]"
             FAIL_REGULAR_EXPRESSION "header missed a B-cannot case;H1 lag\\), [1-9][0-9]* with none;PRED_TARGET case")
endif()
if(TARGET SDL3::SDL3 AND YSP_BUILD_EXAMPLES)
    # The jsPsych-style trials of examples/response/ (docs/response.md,
    # "What the examples show"); the two with a sound need miniaudio.
    foreach(_t keyboard same_different srt adjustment mouse_tracking visuomotor copying two_keyboards posner bimanual)
        ysp_add_program(trial_${_t} examples/response/trial_${_t}.c rig methods)
    endforeach()
    # The 2AFC staircase reads its viewing geometry from the rig profile
    # (ysp/rigfile.h), which brings ysp/device.h.
    ysp_add_program(trial_2afc_adaptive examples/response/trial_2afc_adaptive.c rig methods devices)
    # PsychoPy's dots.py as a trial (docs/rig_spec.md 15.5): RDK direction
    # discrimination, each row with the field's replay digest.
    ysp_add_program(trial_rdk examples/rdk/trial_rdk.c rig methods)
    # The web demos (docs/web.md): examples/web/build.sh compiles them with
    # emcc; here they build natively, so --sim checks them on CI.
    ysp_add_program(web_tutorial examples/web/tutorial.c rig methods)
    ysp_add_program(web_rdk_staircase examples/web/rdk_staircase.c rig methods)
    ysp_add_program(web_selftest examples/web/selftest.c rig)
    if(TARGET ysp::miniaudio)
        foreach(_t audio_keyboard stop_signal timed_response)
            ysp_add_program(trial_${_t} examples/response/trial_${_t}.c rig methods)
        endforeach()
        # PTB's PsychPortAudioTimingTest (docs/rig_spec.md 16.6): a flash and
        # a click for one time, the records, and line boards in hardware mode.
        ysp_add_program(audio_av_sync examples/audio/av_sync.c rig devices)
        # its web form (docs/web.md): the records and the audio callbacks
        ysp_add_program(web_av_sync examples/web/av_sync.c rig)
        # PsychoPy's movie demos (docs/rig_spec.md 15.5): RT from a video
        # frame's flip record, pause and seek by keys, a soundtrack stream.
        ysp_add_program(trial_movie examples/video/trial_movie.c rig methods)
        # docs/video.md's "The soundtrack on WASAPI" measurement: a movie on
        # the sound device's clock, with the numbers of its tables.
        ysp_add_program(video_soundtrack examples/video/soundtrack.c rig methods)
    endif()
    # PsychoPy's color and monitor demos (docs/rig_spec.md 15.5): a patch
    # through the calibration, walked in hue and chroma by keys.
    ysp_add_program(color_patch examples/color/patch.c rig)
    # PsychoPy's Sternberg demo (docs/rig_spec.md 15.5): a timed sequence as
    # an op table, digits from ysp/outline.h. trial_stroop and trial_images
    # are in pack/CMakeLists.txt: they need the layout library and ypak.
    ysp_add_program(trial_sternberg examples/timeline/trial_sternberg.c rig methods)
    # PsychoPy's EEG demos (docs/rig_spec.md 15.5): stimulus, response and
    # end codes through the rig profile's trigger role, each write's record
    # in the row.
    ysp_add_program(trial_eeg_triggers examples/device/trial_eeg_triggers.c rig methods devices)
    # PsychoPy's fMRI demos: trials on a base anchored at a scanner pulse,
    # pulses from a key, a line board or an emulator thread.
    ysp_add_program(trial_scanner_sync examples/timeline/trial_scanner_sync.c rig methods devices)
    # gammaMotionNull.py: the display's gamma by motion nulling through the
    # output stage's table, a staircase on the null.
    ysp_add_program(gfx_gamma_null examples/gfx/gamma_null.c rig methods devices)
    # The MCU photodiode on ysp/device.h, its events over ysp/screen.h's
    # input bridge: the first real device's hand test.
    ysp_add_program(photodiode_check examples/device/photodiode_check.c rig devices)
    # A response box's press to its trigger's write (docs/experiment_format.md,
    # G8): the measurement behind the input-thread rule.
    ysp_add_program(response_lag examples/device/response_lag.c rig devices)
    # The LabStreamer against flip records over LSL (docs/net.md): the hand
    # test of ysp/net.h.
    ysp_add_program(net_labstreamer_flip examples/net/labstreamer_flip.c rig devices)
    # ysp/eye.h's mouse emulation in a window: the mouse as the gaze, a
    # calibration the frame loop draws, a gaze-contingent dot.
    ysp_add_program(eye_mouse_gaze examples/eye/mouse_gaze.c rig devices)
    # A pre-trial fixation check: the emulation's gaze events through a
    # ysp/sig.h graph (lowpass, distance, a hold and a break), D20's retry.
    ysp_add_program(trial_fixation_check examples/eye/trial_fixation_check.c rig devices)
    # The webcam gaze backend of ysp/eye.h, frames from SDL3's camera
    # (docs/eye.md, "The webcam backend"): calibrate, validate, draw the gaze.
    ysp_add_program(eye_webcam examples/eye/webcam.c rig devices)
endif()

# ysp/video.h: ysp::rig carries pl_mpeg when it was found, else these build
# without MPEG-1. The test has its own scripted decoder; it compares QOI
# bytes with qoi.h when that was fetched.
if(NOT TARGET ysp::pl_mpeg)
    foreach(t compile_video_c compile_video_cxx video_play video_bench trial_movie video_soundtrack)
        if(TARGET ${t})
            target_compile_definitions(${t} PRIVATE YVID_NO_PL_MPEG)
        endif()
    endforeach()
endif()

# ysp/video.h loads AVFoundation, CoreMedia, CoreVideo, VideoToolbox and
# libobjc at run time on Apple platforms (as it loads Media Foundation on
# Windows), so its programs link nothing more. Only the SDK check, which
# compares the header's copies with the frameworks' own symbols, links them.
if(APPLE AND TARGET compile_video_avf)
    target_link_libraries(compile_video_avf PRIVATE
        "-framework CoreFoundation" "-framework CoreMedia" "-framework CoreVideo" "-framework VideoToolbox")
endif()

# ysp/audio.h, ysp/screen.h and ysp/video.h implemented in one translation
# unit, audio first and screen first, as C and as C++: their Windows headers
# must not redefine each other's macros under /WX (audio.h 0.7.1, C4005 on
# CLSCTX_ALL). Each header's own checks have one header per unit.
if(YSP_BUILD_TESTS AND TARGET SDL3::SDL3 AND TARGET ysp::miniaudio
   AND CMAKE_SYSTEM_NAME IN_LIST YSP_PLATFORMS_video)
    foreach(lang c cxx)
        if(lang STREQUAL "c")
            set(_src tests/compile/order_audio_screen.c)
        else()
            set(_src tests/compile/order_audio_screen.cpp)
        endif()
        ysp_add_program(compile_order_audio_screen_${lang} ${_src} rig)
        add_test(NAME compile_order_audio_screen_${lang} COMMAND compile_order_audio_screen_${lang})
        ysp_add_program(compile_order_screen_audio_${lang} ${_src} rig)
        target_compile_definitions(compile_order_screen_audio_${lang} PRIVATE YSP_TEST_SCREEN_FIRST)
        add_test(NAME compile_order_screen_audio_${lang} COMMAND compile_order_screen_audio_${lang})
    endforeach()
endif()
# Every header with its implementation after the macros <windows.h>
# defines on ordinary names (hyper, small, near, min, ERROR and others),
# set by hand: a user's <windows.h> before a ysp header must not break it
# (aep.h 0.16.0's desc.hyper did). It checks on Linux and prints "skipped"
# elsewhere; tests/compile/windows_macros.c says where each definition is
# from and why.
if(YSP_BUILD_TESTS AND TARGET SDL3::SDL3 AND TARGET ysp::miniaudio
   AND CMAKE_SYSTEM_NAME IN_LIST YSP_PLATFORMS_video)
    foreach(lang c cxx)
        if(lang STREQUAL "c")
            set(_src tests/compile/windows_macros.c)
        else()
            set(_src tests/compile/windows_macros.cpp)
        endif()
        ysp_add_program(compile_windows_macros_${lang} ${_src} rig methods devices)
        add_test(NAME compile_windows_macros_${lang} COMMAND compile_windows_macros_${lang})
    endforeach()
endif()
# ysp/video.h's and ysp/screen.h's implementations linked against the
# shims of bindings/share/ instead of audio.h's and timeline.h's, as
# ysp-vis builds them: a call to a function the tables do not forward, or
# a private name of audio.h's implementation (video.h 0.5.0), fails here.
# With SDL3, as the other video checks; CI builds it in the Screen job.
if(YSP_BUILD_TESTS AND TARGET SDL3::SDL3 AND CMAKE_SYSTEM_NAME IN_LIST YSP_PLATFORMS_video)
    foreach(lang c cxx)
        if(lang STREQUAL "c")
            set(_src tests/compile/share_shims.c)
        else()
            set(_src tests/compile/share_shims.cpp)
        endif()
        ysp_add_program(compile_share_shims_${lang} ${_src} rig)
        target_include_directories(compile_share_shims_${lang} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/bindings/share)
        add_test(NAME compile_share_shims_${lang} COMMAND compile_share_shims_${lang})
    endforeach()
endif()
# Built with YVID_FFMPEG, run as if FFmpeg were not installed: a program must
# start and a frame sequence must play.
if(YSP_VIDEO_FFMPEG AND YSP_BUILD_TESTS AND TARGET SDL3::SDL3)
    ysp_add_program(test_video_ffmpeg_missing tests/adapt/video_ffmpeg_missing_test.c rig)
    add_test(NAME test_video_ffmpeg_missing COMMAND test_video_ffmpeg_missing)
    if(NOT TARGET ysp::pl_mpeg)
        target_compile_definitions(test_video_ffmpeg_missing PRIVATE YVID_NO_PL_MPEG)
    endif()
endif()
if(TARGET test_video AND YSP_QOI_DIR)
    target_include_directories(test_video PRIVATE ${YSP_QOI_DIR})
    target_compile_definitions(test_video PRIVATE YVID_TEST_QOI_REF)
endif()

if(YSP_BUILD_LAYOUT)
    # The vendored trees are not in git (third_party/README.md): fetch them
    # once. Configure never downloads by itself.
    foreach(_tp harfbuzz/src/harfbuzz.cc sheenbidi/Source/SheenBidi.c libunibreak/src/linebreak.c
                budouxc/src/budoux.c skribidi/src/skb_layout.c)
        if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/${_tp})
            message(FATAL_ERROR "YSP_BUILD_LAYOUT: third_party/${_tp} is missing. Fetch and verify the "
                "layout sources once, from the repository root:
"
                "    uv run --no-project python tools/vendor_layout.py --write
"
                "(or python3 tools/vendor_layout.py --write; it needs git for the patches)")
        endif()
    endforeach()
    add_subdirectory(third_party)
endif()
if(YSP_BUILD_PACK AND (NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lodepng/lodepng.cpp OR
                        NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb/stb_image.h OR
                        NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pl_mpeg/pl_mpeg.h OR
                        NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/libsamplerate/src_sinc.c))
    message(FATAL_ERROR "YSP_BUILD_PACK: third_party/lodepng, stb, pl_mpeg or libsamplerate is missing. Fetch and verify them once, from the "
        "repository root:\n"
        "    uv run --no-project python tools/vendor_pack.py --write\n"
        "(or python3 tools/vendor_pack.py --write)")
endif()
if(YSP_BUILD_LAYOUT OR YSP_BUILD_PACK)
    add_subdirectory(pack)
endif()
if(YSP_BUILD_PLAYER)
    add_subdirectory(player)
endif()
if(YSP_BUILD_DESIGNER)
    if(NOT (YSP_BUILD_PLAYER AND YSP_BUILD_PACK AND YSP_BUILD_LAYOUT))
        message(FATAL_ERROR "YSP_BUILD_DESIGNER needs YSP_BUILD_PLAYER, YSP_BUILD_PACK and YSP_BUILD_LAYOUT ON")
    endif()
    add_subdirectory(designer)
endif()

if((YSP_TRACY_CHECK AND YSP_BUILD_TESTS) OR YSP_TRACY)
    include(FetchContent)
    # The tag ysp/rt.h's STATUS names. On demand and silent: the check runs
    # on CI, where nothing connects and nothing should broadcast.
    set(TRACY_ENABLE       ON CACHE BOOL "" FORCE)   # Tracy's own default is OFF
    set(TRACY_ON_DEMAND    ON CACHE BOOL "" FORCE)
    set(TRACY_NO_BROADCAST ON CACHE BOOL "" FORCE)
    FetchContent_Declare(tracy
        GIT_REPOSITORY https://github.com/wolfpld/tracy.git
        GIT_TAG        v0.14.1
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(tracy)
    if(YSP_TRACY_CHECK AND YSP_BUILD_TESTS)
        ysp_add_program(compile_rt_tracy tests/compile/rt.c core)
        target_compile_definitions(compile_rt_tracy PRIVATE YRT_TRACY)
        target_link_libraries(compile_rt_tracy PRIVATE Tracy::TracyClient)
        add_test(NAME compile_rt_tracy COMMAND compile_rt_tracy)
    endif()
    if(YSP_TRACY)
        get_property(profiled GLOBAL PROPERTY YSP_PROFILED_TARGETS)
        foreach(t IN LISTS profiled)
            target_link_libraries(${t} PRIVATE Tracy::TracyClient)
        endforeach()
    endif()
endif()
