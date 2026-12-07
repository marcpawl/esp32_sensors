// Tests for the scale-tagged Celsius temperature (`utility/temperature.hpp`).
//
// The point of the type is that the scale travels with the value, so the cases
// pin the raw/degree mapping for each permitted exponent and confirm the
// hundredths value the chip sensor reports comes back as the same degrees.
#include <type_traits>

#include <cstdint>

#include "unity.h"
#include "utility/temperature.hpp"

using thermo::utility::Celsius;
using thermo::utility::CentiCelsius;
using thermo::utility::DeciCelsius;

namespace {

// Unity's double assertions are not enabled in this configuration, so compare
// through the nearest float; every value below is exactly representable that
// way apart from the extreme -327.68, which is consistent on both sides.
void assert_celsius(double expected, double actual)
{
    TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(expected),
                            static_cast<float>(actual));
}

}  // namespace

TEST_CASE("temperature: the type is a plain two-byte value", "[temperature]")
{
    static_assert(std::is_trivially_copyable_v<CentiCelsius>);
    static_assert(sizeof(CentiCelsius) == sizeof(std::int16_t));
    static_assert(!std::is_convertible_v<std::int16_t, CentiCelsius>);
    TEST_PASS();
}

TEST_CASE("temperature: default construction is zero degrees", "[temperature]")
{
    CentiCelsius const temperature;
    TEST_ASSERT_EQUAL_INT16(0, temperature.raw());
    assert_celsius(0.0, temperature.celsius());
}

TEST_CASE("temperature: construction keeps the encoded value", "[temperature]")
{
    CentiCelsius const temperature{2350};
    TEST_ASSERT_EQUAL_INT16(2350, temperature.raw());
    assert_celsius(23.50, temperature.celsius());
}

TEST_CASE("temperature: hundredths scale to whole degrees", "[temperature]")
{
    assert_celsius(0.0, CentiCelsius{0}.celsius());
    assert_celsius(-5.0, CentiCelsius{-500}.celsius());
    assert_celsius(23.5, CentiCelsius{2350}.celsius());
}

TEST_CASE("temperature: tenths and whole degrees scale", "[temperature]")
{
    assert_celsius(-0.1, DeciCelsius{-1}.celsius());
    assert_celsius(12.3, DeciCelsius{123}.celsius());
    assert_celsius(23.0, Celsius{23}.celsius());
    assert_celsius(-5.0, Celsius{-5}.celsius());
}

TEST_CASE("temperature: extreme values keep their full range", "[temperature]")
{
    CentiCelsius const lowest{-32768};
    TEST_ASSERT_EQUAL_INT16(-32768, lowest.raw());
    assert_celsius(-327.68, lowest.celsius());

    CentiCelsius const highest{32767};
    TEST_ASSERT_EQUAL_INT16(32767, highest.raw());
    assert_celsius(327.67, highest.celsius());
}
