# Tester package: `cmake -P` script run by the `package` target (CMakeLists.txt, `just package`).
#
# Stages the files a player needs under the game's own layout and zips them, so the archive is
# extracted straight into the Mass Effect Legendary Edition folder (the one holding Game/):
#
#   Game/ME1/Binaries/Win64/ASI/LE1Access.asi, LE1Access.core.dll (+ PDBs)
#   Game/ME1/Binaries/Win64/ASI/LE1Access/Sounds/*.wav, LE1Access/AD/*.wav
#   Game/Launcher/ASI/LELAccess.asi (+ PDB)
#   LE1Access-README.txt, LE1Access-install-loader.cmd + .ps1
#
# PDBs ship beside the binaries, as `just deploy` installs them, so crash dumps and stacks from a
# tester's machine resolve. The ASI loader is not in the archive: LEBinkProxy replaces the game's
# bink2w64.dll, so packaging/LE1Access-install-loader.ps1 downloads and installs the files ME3Tweaks
# Mod Manager installs (pinned commit + SHA-256).
#
# Inputs (-D): SOURCE_DIR, STAGE_DIR, OUT_DIR, VERSION, STUB, CORE, LAUNCHER, STUB_PDB, CORE_PDB,
# LAUNCHER_PDB.

foreach(var SOURCE_DIR STAGE_DIR OUT_DIR VERSION STUB CORE LAUNCHER STUB_PDB CORE_PDB LAUNCHER_PDB)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "Package.cmake: -D${var} missing")
    endif()
endforeach()

# Name: LE1Access-<version>-<commit>[-dirty].zip, so a tester's report names the exact build.
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY "${SOURCE_DIR}"
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE rc ERROR_QUIET)
if(NOT rc EQUAL 0 OR commit STREQUAL "")
    set(commit "nogit")
endif()
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY "${SOURCE_DIR}"
    OUTPUT_VARIABLE dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT dirty STREQUAL "")
    string(APPEND commit "-dirty")
endif()
set(name "LE1Access-${VERSION}-${commit}")

file(REMOVE_RECURSE "${STAGE_DIR}")
set(asi "${STAGE_DIR}/Game/ME1/Binaries/Win64/ASI")
set(launcher "${STAGE_DIR}/Game/Launcher/ASI")
file(MAKE_DIRECTORY "${asi}/LE1Access/Sounds" "${launcher}" "${OUT_DIR}")

file(COPY "${STUB}" "${STUB_PDB}" "${CORE}" "${CORE_PDB}" DESTINATION "${asi}")
file(COPY "${LAUNCHER}" "${LAUNCHER_PDB}" DESTINATION "${launcher}")
file(GLOB sounds "${SOURCE_DIR}/assets/sounds/*.wav")
file(COPY ${sounds} DESTINATION "${asi}/LE1Access/Sounds")

# Cutscene audio description: the same WAVs `just ad-install` builds (needs python + ffmpeg).
find_program(PYTHON NAMES python python3 REQUIRED)
execute_process(COMMAND "${PYTHON}" "${SOURCE_DIR}/tools/build_ad.py" --dest "${asi}"
    RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Package.cmake: tools/build_ad.py failed (${rc})")
endif()

set(LE1ACCESS_PACKAGE "${name}")
configure_file("${SOURCE_DIR}/packaging/README.txt" "${STAGE_DIR}/LE1Access-README.txt" @ONLY
    NEWLINE_STYLE CRLF)

# ASI loader installer (downloads ME3Tweaks Mod Manager's LEBinkProxy). Copied as data, CRLF.
foreach(f LE1Access-install-loader.cmd LE1Access-install-loader.ps1)
    file(READ "${SOURCE_DIR}/packaging/${f}" text)
    file(CONFIGURE OUTPUT "${STAGE_DIR}/${f}" CONTENT "${text}" @ONLY NEWLINE_STYLE CRLF)
endforeach()

set(zip "${OUT_DIR}/${name}.zip")
file(REMOVE "${zip}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${zip}" --format=zip
        Game LE1Access-README.txt LE1Access-install-loader.cmd LE1Access-install-loader.ps1
    WORKING_DIRECTORY "${STAGE_DIR}" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Package.cmake: zip failed (${rc})")
endif()

file(SIZE "${zip}" size)
math(EXPR kib "${size} / 1024")
message(STATUS "Package: ${zip} (${kib} KiB)")
