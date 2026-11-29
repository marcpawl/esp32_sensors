// Linux-only overflow assert cases for static_string.
//
// Each case forks and execs the standalone static_string_assert program, so an
// expected abort cannot take down the Unity runner. The process helpers are not
// available on the chip, which links only test_static_string.cpp.
#include "assert_unity_support.hpp"
#include "unity.h"

namespace {

const assert_test_support::AssertProgramPath& assert_program()
{
    static const auto path =
        assert_test_support::assert_program_path("static_string_assert");
    return path;
}

}  // namespace

TEST_CASE("static_string: constructing past capacity aborts",
          "[static_string][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "construct_overflow"));
}

TEST_CASE("static_string: string_view construction past capacity aborts",
          "[static_string][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "construct_string_view_overflow"));
}

TEST_CASE("static_string: append past capacity aborts",
          "[static_string][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "append_overflow"));
}

TEST_CASE("static_string: assign past capacity aborts",
          "[static_string][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "assign_overflow"));
}

TEST_CASE("static_string: push_back when full aborts",
          "[static_string][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "push_back_when_full"));
}

TEST_CASE("static_string: back when empty aborts", "[static_string][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "back_when_empty"));
}

TEST_CASE("static_string: pop_back when empty aborts",
          "[static_string][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "pop_back_when_empty"));
}
