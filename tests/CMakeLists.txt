# Graph kernel conformance suite (copied from X2Access). Compiles src/common/Graph/** STANDALONE — no
# game SDK, Prism, or Windows include paths or links — which is what enforces the kernel/host
# boundary (graph-a11y spec §0). Needs no game to run: `just test`.
add_executable(GraphTests
    graph/TestHarness.hpp
    graph/TestMain.cpp
    graph/GraphBuilderTests.cpp
    graph/KeyGraphTests.cpp
    graph/GraphAnnouncerTests.cpp
    graph/FlyoutTests.cpp
    graph/GraphSheetTests.cpp
    ${CMAKE_SOURCE_DIR}/src/common/Graph/GraphBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/common/Graph/GraphSheet.cpp
    ${CMAKE_SOURCE_DIR}/src/common/Graph/KeyGraph.cpp
    ${CMAKE_SOURCE_DIR}/src/common/Graph/GraphAnnouncer.cpp
)

target_include_directories(GraphTests PRIVATE
    ${CMAKE_SOURCE_DIR}/src/common
    ${CMAKE_CURRENT_SOURCE_DIR}/graph
)

if(MSVC)
    target_compile_options(GraphTests PRIVATE /W3 /utf-8 /permissive-)
endif()

add_test(NAME GraphTests COMMAND GraphTests)

# The other half of the boundary. The Windows SDK sits on MSVC's DEFAULT include path, so the
# target above would happily compile an `#include <windows.h>` in the kernel. This script reads
# the includes instead of compiling them; it needs no game, no SDK and no compiler.
add_test(NAME GraphKernelBoundary
    COMMAND ${CMAKE_COMMAND}
        -DKERNEL_DIR=${CMAKE_SOURCE_DIR}/src/common/Graph
        -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckKernelIncludes.cmake)
