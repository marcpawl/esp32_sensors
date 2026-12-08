// Shared assert-trigger cases for thermo::espidfcpp::deep_sleep.
//
// The normal case sleeps then exits 0 (simulated reboot). The invalid-argument
// case must abort. They are compiled into the standalone `deep_sleep_assert`
// program and forked by the Unity cases.
#pragma once

#include <array>
#include <chrono>
#include <span>

#include "assert_test_support.hpp"
#include "espidfcpp/deep_sleep.hpp"

namespace deep_sleep_assert_cases {

using assert_test_support::Case;

// Sleeps for at least 2 seconds then exits 0 via the linux deep-sleep stub.
inline void sleeps_then_exits()
{
    thermo::espidfcpp::deep_sleep(std::chrono::seconds{2});
}

// A negative duration is invalid and must abort.
inline void negative_duration_aborts()
{
    thermo::espidfcpp::deep_sleep(std::chrono::seconds{-1});
}

inline std::span<const Case> cases() noexcept
{
    static constexpr std::array<Case, 2> kCases{{
        {"sleeps_then_exits", sleeps_then_exits},
        {"negative_duration_aborts", negative_duration_aborts},
    }};
    return kCases;
}

}  // namespace deep_sleep_assert_cases
