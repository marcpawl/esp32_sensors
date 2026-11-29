// Linux-only overflow assert cases for static_vector.
//
// Each case forks and execs the standalone static_vector_assert program, so an
// expected abort cannot take down the Unity runner. The process helpers are not
// available on the chip, which links only test_static_vector.cpp.
#include "assert_unity_support.hpp"
#include "unity.h"

namespace {

const assert_test_support::AssertProgramPath& assert_program()
{
    static const auto path =
        assert_test_support::assert_program_path("static_vector_assert");
    return path;
}

}  // namespace

TEST_CASE("static_vector: push_back(lvalue) when full aborts",
          "[static_vector][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "push_back_lvalue_when_full"));
}

TEST_CASE("static_vector: push_back(rvalue) when full aborts",
          "[static_vector][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "push_back_rvalue_when_full"));
}

TEST_CASE("static_vector: emplace_back when full aborts",
          "[static_vector][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "emplace_back_when_full"));
}

TEST_CASE("static_vector: resize past capacity aborts",
          "[static_vector][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "resize_past_capacity"));
}
