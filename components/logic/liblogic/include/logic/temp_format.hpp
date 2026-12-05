// Temperature serialization (§9.3) and the "no reading" sentinel (§4.1).
//
// Part of the `liblogic` component: the rounding/formatting rules and the
// `kTempNull` sentinel are application vocabulary shared by the sample buffer,
// the payload builder, and the host tests, not a property of any particular
// board. The component has no ESP-IDF dependency, so both the firmware and the
// `linux`-target tests use the same implementation.
//
// The formatter is defined here rather than in a `.cpp`: a `constexpr` function
// is implicitly `inline` and must be defined in every translation unit that
// uses it, so callers can evaluate it in a constant expression.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>

#include "utility/static_string.hpp"

namespace thermo::logic {

// Sentinel for "no reading" (§4.1): 0x8000.
constexpr std::int16_t kTempNull = static_cast<std::int16_t>(0x8000);

// The JSON numeric text, at most "-3276.8" (7 characters).
using TempText = utility::static_string<8>;

// §9.3 formatting: round-half-away-from-zero at one decimal place.
// Returns the JSON numeric text (e.g. "24.0", "-0.5"). Never emits a trailing
// '+' or exponent, so the result is always a valid JSON number. `constexpr`, so
// callers can format at compile time.
[[nodiscard]] constexpr TempText format_temp_c_x100(
    std::int16_t temp_c_x100) noexcept
{
    // §9.3 round-half-away-from-zero at one decimal place:
    //   sign = (v < 0) ? -1 : 1
    //   a    = abs(v)
    //   q    = a / 10;  r = a % 10
    //   if (r >= 5) q += 1
    //   result = sign * q
    const bool negative = temp_c_x100 < 0;
    // Use int to avoid overflow when negating a large negative int16 value.
    const int magnitude = negative ? -static_cast<int>(temp_c_x100)
                                   : static_cast<int>(temp_c_x100);
    int tenths = magnitude / 10;
    if (magnitude % 10 >= 5) {
        ++tenths;
    }
    const int value = negative ? -tenths : tenths;

    // `value` is in tenths; split into magnitude parts. C integer division
    // truncates toward zero, so work on the absolute value and emit the sign
    // explicitly: for -1 <= value <= 0 the whole part is 0, and relying on the
    // sign of `value % 10` would drop the '-' (e.g. -0.5 -> "0.5").
    const int abs_value = (value < 0) ? -value : value;
    const int whole = abs_value / 10;
    const int frac = abs_value % 10;

    // A negative input that rounds to zero must render as "0.0", not "-0.0".
    const bool emit_sign = negative && abs_value != 0;

    // Written straight into the fixed-capacity string: no intermediate buffer,
    // no locale, no format runtime, and the whole function stays usable in a
    // constant expression. Consequences:
    //   * `whole` is at most 327 (from 3276.7), so three digit slots suffice;
    //   * `frac` is a single decimal digit.
    TempText out;
    if (emit_sign) {
        out.push_back('-');
    }

    char digits[3]{};
    std::size_t count = 0;
    int rest = whole;
    do {
        digits[count++] = static_cast<char>('0' + rest % 10);
        rest /= 10;
    } while (rest != 0);
    while (count > 0) {
        out.push_back(digits[--count]);
    }

    out.push_back('.');
    out.push_back(static_cast<char>('0' + frac));
    return out;
}

}  // namespace thermo::logic
