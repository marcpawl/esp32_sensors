# `hal_common` is the only component under test, so it is the only
# requirement. WHOLE_ARCHIVE is required so the TEST_CASE registrations in the
# test sources are linked into the final executable even though nothing
# references them.

set(test_srcs
    "test_main.cpp"
    "test_hal_gpio.cpp"
    "test_hal_board_types.cpp"
    "test_hal_sleep_types.cpp"
)

idf_component_register(
    SRCS ${test_srcs}
    INCLUDE_DIRS
        "."
    REQUIRES
        hal_common
    PRIV_REQUIRES
        unity
    WHOLE_ARCHIVE
)
