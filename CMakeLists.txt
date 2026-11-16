cmake_minimum_required(VERSION 3.25)
project(LE1Access VERSION 0.1.0 LANGUAGES C CXX)

# MSVC 19.51+ emits UTF-8 /showIncludes output even when the console uses an OEM code page (and
# localised: Russian here). CMake's AUTO decoding can corrupt Ninja's prefix and silently lose every
# header dependency, so probe the real prefix from the compiler.
if(MSVC AND MSVC_VERSION GREATER_EQUAL 1951 AND CMAKE_GENERATOR MATCHES "^Ninja")
    include(cmake/DetectMsvcIncludes.cmake)
endif()

# LE1Access — a screen-reader accessibility layer for Mass Effect 1 (Legendary Edition).
#
# Loaded as a native .asi plugin by ME3Tweaks' LE Bink ASI Loader (third_party/LEBinkProxy), which
# replaces Game/ME1/Binaries/Win64/bink2w64.dll and loads every *.asi from Binaries/Win64/ASI/.
# Talks to the game through the LE1 UE3 SDK and the shared ASI helpers in third_party/LEASIMods,
# and to screen readers through Prism (third_party/prism).

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "LE1Access targets the 64-bit Windows build of Mass Effect LE. Configure for x64.")
endif()

option(LE1ACCESS_TRACE_EVENTS
    "Log every distinct UFunction that passes through ProcessEvent (research builds)" ON)
option(LE1ACCESS_DEVSERVER
    "Build the loopback dev harness (src/engine/dev, src/common/dev, docs/dev-harness.md); still needs the runtime marker file" OFF)
option(LE1ACCESS_BUILD_TESTS "Build the Graph kernel conformance tests" ON)

# ---- MSVC runtime, pinned before any dependency configures --------------------------------------
#
# Static (/MT): an ASI is loaded into a process we do not control and must not depend on a VC++
# redistributable being installed. This also matches the LEASIMods template projects. It is
# cache-FORCEd because Prism sets CMAKE_MSVC_RUNTIME_LIBRARY itself off CMAKE_BUILD_TYPE — unpinned,
# a mismatched build type would link a /MT Prism into a /MTd plugin.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "" FORCE)

# ---- Prism (speech) -----------------------------------------------------------------------------
#
# github.com/ethindp/prism, MPL-2.0, pinned to v0.18.3 (same pin as tld-access, Sunless Sea,
# Stellaris and CyberAccess). Vendored UNMODIFIED as a submodule, so the upstream tag is the
# corresponding source.
#
# STATIC, which also makes Prism define PRISM_STATIC for us. Prism defaults to BUILD_SHARED_LIBS
# ON, so the pin must be in the cache before its options run.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

# The only shim is a drop-in Tolk replacement DLL for OTHER programs; nothing here needs it.
set(PRISM_ENABLE_SHIMS OFF CACHE BOOL "" FORCE)
set(PRISM_ENABLE_TOLK_SHIM OFF CACHE BOOL "" FORCE)

# Discontinued readers, but they cost a few KB and a player still on one would otherwise get nothing.
set(PRISM_ENABLE_LEGACY_BACKENDS ON CACHE BOOL "" FORCE)
set(PRISM_ENABLE_SYSTEM_ACCESS_BACKEND ON CACHE BOOL "" FORCE)
set(PRISM_ENABLE_WINDOW_EYES_BACKEND ON CACHE BOOL "" FORCE)

set(PRISM_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(PRISM_ENABLE_DEMOS OFF CACHE BOOL "" FORCE)
set(PRISM_ENABLE_GDEXTENSION OFF CACHE BOOL "" FORCE)
set(PRISM_ENABLE_LINTING OFF CACHE BOOL "" FORCE)

# Prism builds import libraries for delay-loaded readers with the MSVC librarian, found by a bare
# PATH search that only succeeds inside a Developer Command Prompt. lib.exe sits next to cl.exe,
# so point the search there before Prism's own find_program runs.
if(MSVC AND NOT PRISM_LIB_TOOL)
    get_filename_component(_msvc_bin_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    find_program(PRISM_LIB_TOOL NAMES lib llvm-lib HINTS "${_msvc_bin_dir}")
endif()

add_subdirectory(third_party/prism EXCLUDE_FROM_ALL)

# ---- LEASIMods (LE1 SDK + shared ASI helpers) ---------------------------------------------------
#
# Header-only, and NOT include-guard-safe across translation units: Common.h and the generated
# SDK define non-inline functions in headers. Exactly ONE TU may include them — src/le1/game/plugin.cpp.
# Everything else reaches the game through that TU's own small interface.
set(LEASIMODS_DIR "${CMAKE_SOURCE_DIR}/third_party/LEASIMods")
set(LE1_SDK_DIR "${LEASIMODS_DIR}/LE1-ASI-Plugins/LE1-SDK")

# ---- source layout ------------------------------------------------------------------------------
#
#   src/common/  no game or engine content (Graph kernel, navigator, speech, sfx, input, scanner core)
#   src/engine/  the UE3/LE layer, the same source for every LE game but built against its own SDK
#   src/le1/     Mass Effect 1 content (recipes, combat, galaxy, Mako, HUD feed, vocab, settings)
#   src/launcher/  LELAccess, the LE launcher plugin (shared by all three games)
#
# Each game target puts common, engine and its own game folder on the include path, and includes are
# written relative to those roots ("navigator/recipe.h", "game/world.h"), so a per-game header such as
# "vocab.h" or "navigator/recipes.h" resolves to that game's copy.
set(LE1_INCLUDE_ROOTS
    "${CMAKE_SOURCE_DIR}/src/common"
    "${CMAKE_SOURCE_DIR}/src/engine"
    "${CMAKE_SOURCE_DIR}/src/le1")

# ---- the plugin: stub + core --------------------------------------------------------------------
#
# Two modules, shipped to everyone (docs/hot-reload.md). LE1Access.asi (target LE1AccessStub) is
# what LEBinkProxy loads: it holds no mod logic, owns the ProcessEvent hook and loads
# LE1Access.core.dll (target LE1Access, everything else), which it can swap for a rebuilt one while
# the game runs. The core is a .dll, never .asi, so the proxy does not load it on its own.

add_library(LE1AccessStub SHARED src/engine/stub/stub.cpp)
target_include_directories(LE1AccessStub PRIVATE ${LE1_INCLUDE_ROOTS})
target_compile_definitions(LE1AccessStub PRIVATE
    UNICODE _UNICODE
    WIN32_LEAN_AND_MEAN NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    LE1ACCESS_VERSION="${PROJECT_VERSION}")
if(MSVC)
    # SPI_PLUGINSIDE_SUPPORT assigns string literals to wchar_t*.
    target_compile_options(LE1AccessStub PRIVATE /W3 /utf-8 /Zc:preprocessor /Zi /Zc:strictStrings-)
    target_link_options(LE1AccessStub PRIVATE /DEBUG
        $<$<NOT:$<CONFIG:Debug>>:/OPT:REF>
        $<$<NOT:$<CONFIG:Debug>>:/OPT:ICF>)
endif()
set_target_properties(LE1AccessStub PROPERTIES
    OUTPUT_NAME "LE1Access"
    SUFFIX ".asi"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_library(LE1Access SHARED
    # common
    src/common/log.cpp
    src/common/speech.cpp
    src/common/input_arbiter.cpp
    src/common/ad_player.cpp
    src/common/sfx.cpp
    src/common/miniaudio_impl.c
    src/common/crash_log.cpp
    src/common/navigator/navigator.cpp
    src/common/scanner/scanner.cpp
    src/common/scanner/autowalk.cpp
    src/common/scanner/drivegrid.cpp
    src/common/scanner/navgrid.cpp
    # Graph A11y Kernel — engine-neutral, STL-only (copied from X2Access; spec in
    # E:/Games/modding/WH40KRTAccess/docs/graph-a11y-spec.md). tests/ compiles it standalone.
    src/common/Graph/GraphBuilder.cpp
    src/common/Graph/GraphSheet.cpp
    src/common/Graph/KeyGraph.cpp
    src/common/Graph/GraphAnnouncer.cpp
    # engine (the SDK TU, le1/game/plugin.cpp, #includes engine/game/*_impl.inl)
    src/engine/subtitles.cpp
    # le1
    src/le1/game/plugin.cpp
    src/le1/settings.cpp
    src/le1/mod_keys.cpp
    src/le1/hud_feed.cpp
    src/le1/galaxy/galaxy_map.cpp
    src/le1/scanner/autodrive.cpp
    src/le1/navigator/recipes/shell.cpp
    src/le1/navigator/recipes/options.cpp
    src/le1/navigator/recipes/new_character.cpp
    src/le1/navigator/recipes/conversation.cpp
    src/le1/navigator/recipes/ingame_menu.cpp
    src/le1/navigator/recipes/skill_game.cpp
    src/le1/navigator/recipes/squad_command.cpp
    src/le1/navigator/recipes/party_select.cpp
    src/le1/navigator/recipes/character_record.cpp
    src/le1/navigator/recipes/inventory.cpp
    src/le1/navigator/recipes/shop.cpp
    src/le1/navigator/recipes/galaxy.cpp
    src/le1/navigator/recipes/area_map.cpp
    src/le1/navigator/recipes/achievements.cpp
    src/le1/navigator/recipes/credits.cpp
)

target_include_directories(LE1Access PRIVATE ${LE1_INCLUDE_ROOTS})
# miniaudio (github.com/mackron/miniaudio, MIT-0 / public domain), pinned to 0.11.26: Sfx's engine,
# compiled once in src/common/miniaudio_impl.c.
target_include_directories(LE1Access PRIVATE "${CMAKE_SOURCE_DIR}/third_party/miniaudio")

target_compile_definitions(LE1Access PRIVATE
    UNICODE _UNICODE
    WIN32_LEAN_AND_MEAN NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    # ME3TweaksHeader.h uses <codecvt>.
    _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS
    _SILENCE_ALL_CXX20_DEPRECATION_WARNINGS
    LE1ACCESS_VERSION="${PROJECT_VERSION}")

if(LE1ACCESS_TRACE_EVENTS)
    target_compile_definitions(LE1Access PRIVATE LE1ACCESS_TRACE_EVENTS)
endif()

# Dev harness: off in release trees, so a shipped .asi holds no socket code at all.
if(LE1ACCESS_DEVSERVER)
    target_sources(LE1Access PRIVATE src/engine/dev/dev_server.cpp src/common/dev/screen_capture.cpp src/common/dev/recorder.cpp)
    target_compile_definitions(LE1Access PRIVATE LE1ACCESS_DEVSERVER)
    target_link_libraries(LE1Access PRIVATE ws2_32 d3d11 dxgi gdiplus mmdevapi)
endif()

target_link_libraries(LE1Access PRIVATE prism::prism)

if(MSVC)
    target_compile_options(LE1Access PRIVATE /W3 /utf-8 /Zc:preprocessor)

    # plugin.cpp is the one TU that pulls in the whole generated SDK and the LEASIMods headers.
    # The SDK is huge (/bigobj), generated, and written for the permissive MSVC dialect of the
    # template projects, so it compiles with /permissive and warnings off. Our own code stays
    # in the other TUs where the full warning set applies.
    # /Zc:preprocessor- because Common.h's writeln/errorln macros are called with no variadic
    # arguments (`writeMsg(L"\n")`) and rely on the legacy preprocessor eating the trailing comma.
    set_source_files_properties(src/le1/game/plugin.cpp PROPERTIES
        COMPILE_FLAGS "/bigobj /permissive /w /Zc:preprocessor-")

    # prism.h declares (1ULL << 63) in an unscoped enum: C4309. Vendored unmodified; speech.cpp is
    # the only TU including it.
    set_source_files_properties(src/common/speech.cpp PROPERTIES COMPILE_FLAGS "/wd4309")

    # Symbols in every config: a Release .asi without a PDB is a crash dump nobody can read.
    # /DEBUG flips the linker to /OPT:NOREF,NOICF, so restore them outside Debug.
    target_compile_options(LE1Access PRIVATE /Zi)
    # /PDBALTPATH: record only the PDB's file name, not its build-tree path. The engine's own stack
    # walker (UE3 appInitStackWalking: SymInitialize with deferred loads, then a lookup on some
    # engine callstack) otherwise opens build/ninja/bin/LE1Access.core.pdb for the core loaded at
    # that moment and keeps it open for the session, and the next link fails with LNK1201.
    target_link_options(LE1Access PRIVATE /DEBUG /PDBALTPATH:%_PDB%
        $<$<NOT:$<CONFIG:Debug>>:/OPT:REF>
        $<$<NOT:$<CONFIG:Debug>>:/OPT:ICF>)
endif()

set_target_properties(LE1Access PROPERTIES
    OUTPUT_NAME "LE1Access.core"
    SUFFIX ".dll"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
# Building the core also builds the stub that loads it.
add_dependencies(LE1Access LE1AccessStub)

# ---- the launcher plugin ------------------------------------------------------------------------
#
# LELAccess.asi reads the LE launcher (Game/Launcher/MassEffectLauncher.exe) aloud: game selection,
# language and the other launcher options, legal screens, popups. The launcher is a standalone
# Scaleform GFx app, so this plugin uses no LE SDK — only the SPI header, for hooks.
add_library(LELAccess SHARED
    src/launcher/plugin.cpp
    src/launcher/gfx.cpp
    src/launcher/launcher_ui.cpp
    src/common/log.cpp
    src/common/speech.cpp
)
target_include_directories(LELAccess PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/src/common")
target_compile_definitions(LELAccess PRIVATE
    UNICODE _UNICODE
    WIN32_LEAN_AND_MEAN NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    LE1ACCESS_VERSION="${PROJECT_VERSION}")
target_link_libraries(LELAccess PRIVATE prism::prism)
if(MSVC)
    target_compile_options(LELAccess PRIVATE /W3 /utf-8 /Zc:preprocessor /Zi)
    # SPI_PLUGINSIDE_SUPPORT assigns string literals to wchar_t*.
    set_source_files_properties(src/launcher/plugin.cpp PROPERTIES COMPILE_FLAGS "/Zc:strictStrings-")
    target_link_options(LELAccess PRIVATE /DEBUG
        $<$<NOT:$<CONFIG:Debug>>:/OPT:REF>
        $<$<NOT:$<CONFIG:Debug>>:/OPT:ICF>)
endif()
set_target_properties(LELAccess PROPERTIES
    OUTPUT_NAME "LELAccess"
    SUFFIX ".asi"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

if(LE1ACCESS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---- deploy -------------------------------------------------------------------------------------

set(MELE_GAME_DIR "C:/Program Files (x86)/Steam/steamapps/common/Mass Effect Legendary Edition"
    CACHE PATH "Mass Effect Legendary Edition install directory (the one holding Game/)")
set(LE1_ASI_DIR "${MELE_GAME_DIR}/Game/ME1/Binaries/Win64/ASI")
set(LAUNCHER_ASI_DIR "${MELE_GAME_DIR}/Game/Launcher/ASI")

add_custom_target(deploy
    COMMAND ${CMAKE_COMMAND} -E make_directory "${LE1_ASI_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:LE1AccessStub>" "${LE1_ASI_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_PDB_FILE:LE1AccessStub>" "${LE1_ASI_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:LE1Access>" "${LE1_ASI_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_PDB_FILE:LE1Access>" "${LE1_ASI_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/sounds" "${LE1_ASI_DIR}/LE1Access/Sounds"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${LAUNCHER_ASI_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:LELAccess>" "${LAUNCHER_ASI_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_PDB_FILE:LELAccess>" "${LAUNCHER_ASI_DIR}/"
    DEPENDS LE1AccessStub LE1Access LELAccess
    COMMENT "Deploying LE1Access.asi + LE1Access.core.dll to ${LE1_ASI_DIR} and LELAccess.asi to ${LAUNCHER_ASI_DIR}"
    VERBATIM)

# ---- package ------------------------------------------------------------------------------------
# Tester zip, extracted into the game folder (cmake/Package.cmake). `just package` builds it from a
# separate tree with the research trace and the dev harness compiled out.

add_custom_target(package
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
        -DSTAGE_DIR=${CMAKE_BINARY_DIR}/package
        -DOUT_DIR=${CMAKE_SOURCE_DIR}/dist
        -DVERSION=${PROJECT_VERSION}
        -DSTUB=$<TARGET_FILE:LE1AccessStub>
        -DCORE=$<TARGET_FILE:LE1Access>
        -DLAUNCHER=$<TARGET_FILE:LELAccess>
        -DSTUB_PDB=$<TARGET_PDB_FILE:LE1AccessStub>
        -DCORE_PDB=$<TARGET_PDB_FILE:LE1Access>
        -DLAUNCHER_PDB=$<TARGET_PDB_FILE:LELAccess>
        -P ${CMAKE_SOURCE_DIR}/cmake/Package.cmake
    DEPENDS LE1AccessStub LE1Access LELAccess
    COMMENT "Packaging the tester zip into ${CMAKE_SOURCE_DIR}/dist"
    VERBATIM)
