# WHOLE_ARCHIVE keeps the TEST_CASE registrations in the final executable even
# though the consolidated runners never name any case symbol.

set(test_srcs
    "test_static_vector.cpp"
    "test_static_string.cpp"
    "test_static_slot.cpp"
    "test_temperature.cpp"
    "test_to_string.cpp"
    "test_sequence_lock.cpp"
)

# The abort cases fork and exec sibling programs and use POSIX process APIs, so
# only the host driver links them.
if(IDF_TARGET STREQUAL "linux")
    list(APPEND test_srcs
        "test_static_string_assert_host.cpp"
        "test_static_vector_assert_host.cpp"
    )
endif()

idf_component_register(
    SRCS ${test_srcs}
    INCLUDE_DIRS
        "."
    REQUIRES
        libutility
    PRIV_REQUIRES
        unity
        freertos
    WHOLE_ARCHIVE
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "assert_test_support.hpp"
    "assert_unity_support.hpp"
    "static_string_assert_cases.hpp"
    "static_vector_assert_cases.hpp"
)

if(IDF_TARGET STREQUAL "linux")
    # The Unity tests fork+exec these programs to verify that contract
    # violations abort, without aborting the runner itself. They are plain host
    # executables (no IDF runtime), emitted beside the consolidated test ELF so
    # the tests can locate them via /proc/self/exe.
    function(add_assert_program name)
        add_executable(${name} "test_${name}.cpp")
        target_link_libraries(${name} PRIVATE idf::libutility)
        target_include_directories(${name} PRIVATE
            "${CMAKE_CURRENT_LIST_DIR}"
        )
        set_target_properties(${name} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        )
        # Plain executables are outside the project's component flag loops, so
        # configure them here. The sanitizer helpers also put both runtimes on
        # each link line, because the programs link instrumented components.
        thermo_enable_gcc_analyzer(${name})
        thermo_enable_compiler_warnings(${name})
        thermo_enable_ubsan(${name})
        thermo_enable_asan(${name})
    endfunction()

    add_assert_program(static_string_assert)
    add_assert_program(static_vector_assert)
endif()
