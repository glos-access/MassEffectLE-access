# Probe the installed compiler for its /showIncludes prefix instead of trusting CMake's guess.
# (Copied from astrogator.) The prefix is localised ("Примечание: включение файла:" on a Russian
# toolset) and MSVC 19.51+ prints it as UTF-8 regardless of the console code page.
set(_le1a_probe_dir "${CMAKE_BINARY_DIR}/CMakeFiles/Le1aShowIncludes")
file(MAKE_DIRECTORY "${_le1a_probe_dir}")
file(WRITE "${_le1a_probe_dir}/le1a_header.h" "\n")
file(WRITE "${_le1a_probe_dir}/main.c" "#include \"le1a_header.h\"\nint le1a_probe;\n")
execute_process(
    COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /c main.c
    WORKING_DIRECTORY "${_le1a_probe_dir}"
    OUTPUT_VARIABLE _le1a_probe_output
    ERROR_VARIABLE _le1a_probe_error
    RESULT_VARIABLE _le1a_probe_result
    ENCODING UTF-8
)
# This is CMake's own include-prefix pattern, with the output decoded as UTF-8 above.
if(_le1a_probe_result EQUAL 0 AND _le1a_probe_output MATCHES
    "(^|\n)([^:\n][^:\n]+:[^:\n]*[^: \n][^: \n]:?[ \t]+)([A-Za-z]:\\\\|\\./|\\.\\\\|/)")
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}")
    set(CMAKE_C_CL_SHOWINCLUDES_PREFIX "${CMAKE_CL_SHOWINCLUDES_PREFIX}")
    set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "${CMAKE_CL_SHOWINCLUDES_PREFIX}")
    message(STATUS "LE1Access: detected UTF-8 MSVC include prefix for Ninja")
else()
    message(FATAL_ERROR "Cannot determine MSVC header dependency prefix: ${_le1a_probe_error}")
endif()
