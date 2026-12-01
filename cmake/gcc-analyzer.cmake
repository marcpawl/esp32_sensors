# GCC's static analyzer (`-fanalyzer`) for this repository's C++ code.
#
# The analyzer is deliberately not run over ESP-IDF or vendored components:
# their sources are not ours to fix, and the analyzer reports findings there
# that would fail the build under `-Werror` (for example, ESP-IDF's
# `wear_levelling` casting a `malloc()` of a flash sector size to `uint32_t*`).
# `third_party/` is excluded for the same reason as the format and clang-tidy
# gates: it is vendored code.
#
# Third-party *headers* included by our sources are outside a component's
# control, so the including source guards them with
# `#pragma GCC diagnostic ignored "-Wanalyzer-..."` around the `#include`
# instead.
#
# Call `thermo_enable_gcc_analyzer()` once after `project()`; the flags then go
# on every component target whose directory is in this repository. Pass explicit
# target names to cover non-component executables a component creates.
#
# The analyzer is off by default. `scripts/dev.py build --analyzer` passes
# `-DTHERMO_GCC_ANALYZER=ON` when it configures the project's dedicated
# `build_*_analyzer` tree, then `scripts/gcc_analyzer.py` replays these
# commands with `-S -o /dev/null`, so the check emits no objects, never links,
# and leaves a normal build tree untouched. A manual `idf.py` build with the
# option on still analyzes while building normally.

option(THERMO_GCC_ANALYZER
    "Enable GCC's static analyzer for this repository's C++ code" OFF)

include("${CMAKE_CURRENT_LIST_DIR}/own-targets.cmake")

# `-fanalyzer` and `-Werror` are paired. Two warning categories come from
# libstdc++ internals: the analyzer cannot model `std::string`'s
# reserve()/reallocation or its `snprintf` model, so it reports leaks and
# reads of uninitialised storage inside libstdc++ headers and at the call
# sites that inline them. Both categories are suppressed locally, where the
# diagnostic is revealed, with the `// NOLINTBEGIN` diagnostic-pragma pattern
# used elsewhere in the tree. Every other analyzer warning fails the build.
set(_thermo_gcc_analyzer_options
    $<$<COMPILE_LANGUAGE:CXX>:-fanalyzer>
    $<$<COMPILE_LANGUAGE:CXX>:-Werror>
)

function(thermo_enable_gcc_analyzer)
    if(NOT THERMO_GCC_ANALYZER)
        return()
    endif()

    if(ARGC GREATER 0)
        foreach(target IN LISTS ARGN)
            target_compile_options(${target} PRIVATE
                ${_thermo_gcc_analyzer_options})
        endforeach()
        return()
    endif()

    thermo_own_component_targets(targets)
    foreach(target IN LISTS targets)
        target_compile_options(${target} PRIVATE
            ${_thermo_gcc_analyzer_options})
    endforeach()
endfunction()
