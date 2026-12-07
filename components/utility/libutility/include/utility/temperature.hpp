// A Celsius temperature whose stored scale is part of its type.
//
// The chip's internal temperature sensor reports hundredths of a degree, but a
// bare `std::int16_t` gives a caller no way to tell `2350` (23.50 °C) from
// `23` degrees. `Temperature<Exponent>` carries the power-of-ten exponent in
// the type, so the compiler rejects a value read at one scale where another is
// expected, and the accessor names say which one you get.
//
// `Exponent` is the power of ten applied to the stored integer to get degrees:
// `Temperature<-2>` stores hundredths (`2350` == 23.50 °C), `Temperature<-1>`
// tenths, and `Temperature<0>` whole degrees. Positive exponents are rejected:
// a temperature in tens of degrees has no use here.
//
// A plain value: no sentinel, no failure state, and trivially copyable. Free of
// ESP-IDF dependencies, so both the chip and the host build it.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

namespace thermo::utility {

template<int Exponent>
class Temperature {
    static_assert(Exponent >= -2 && Exponent <= 0,
                  "Temperature<Exponent> supports only hundredths (-2), tenths "
                  "(-1), and whole degrees (0)");

  public:
    // Zero degrees at the type's own scale.
    constexpr Temperature() noexcept = default;

    // Takes the value already encoded at this scale, e.g.
    // `CentiCelsius{2350}` for 23.50 °C.
    explicit constexpr Temperature(std::int16_t raw) noexcept : raw_(raw) {}

    // The stored integer, still encoded at this scale.
    [[nodiscard]] constexpr std::int16_t raw() const noexcept { return raw_; }

    // The reading in whole degrees Celsius. Exact: every `std::int16_t` value
    // at these scales divides into a `double` without losing precision.
    [[nodiscard]] constexpr double celsius() const noexcept
    {
        return static_cast<double>(raw_) / divisor();
    }

  private:
    // `10^(-Exponent)`: 1 for whole degrees, 10 for tenths, 100 for hundredths.
    // The table is indexed by the statically asserted small exponent, so no
    // runtime power function is needed.
    static constexpr double divisor() noexcept
    {
        constexpr double divisors[] = {1.0, 10.0, 100.0};
        return divisors[-Exponent];
    }

    std::int16_t raw_ = 0;
};

// The chip sensor's scale, and the other two permitted scales.
using CentiCelsius = Temperature<-2>;
using DeciCelsius = Temperature<-1>;
using Celsius = Temperature<0>;

}  // namespace thermo::utility
