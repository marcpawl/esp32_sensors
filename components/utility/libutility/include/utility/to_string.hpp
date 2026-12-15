// Number-to-text formatting into a fixed-capacity sink.
//
// The repository builds JSON, HTML, HTTP headers, and payloads by appending to
// `static_string`s; these helpers do that without a temporary string, locale,
// or format runtime, and stay usable in a constant expression.
#pragma once

#include <array>
#include <concepts>
#include <limits>
#include <type_traits>

#include <cstddef>
#include <cstdint>

namespace thermo::utility {

// A sink accepts characters one at a time (`static_string` does).
template<typename Sink>
concept CharSink = requires(Sink& out, char c) { out.push_back(c); };

// Appends the base-10 representation of `value`. A zero value writes "0".
template<CharSink Sink, std::unsigned_integral T>
    requires(!std::same_as<T, bool>)
constexpr void append_uint(Sink& out, T value) noexcept
{
    // The widest supported value is a 64-bit unsigned integer: 20 digits.
    char digits[std::numeric_limits<std::uint64_t>::digits10 + 1]{};
    std::size_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10U);
        value = static_cast<T>(value / 10U);
    } while (value != 0);
    while (count > 0) {
        out.push_back(digits[--count]);
    }
}

// Appends the base-10 representation of `value`, including the sign.
template<CharSink Sink, std::signed_integral T>
constexpr void append_int(Sink& out, T value) noexcept
{
    using Unsigned = std::make_unsigned_t<T>;
    if (value < 0) {
        out.push_back('-');
        // Two's-complement negation into the unsigned type also handles the
        // minimum value, whose magnitude does not fit the signed type.
        append_uint(out, static_cast<Unsigned>(Unsigned{0} -
                                               static_cast<Unsigned>(value)));
        return;
    }
    append_uint(out, static_cast<Unsigned>(value));
}

// Appends the uppercase hexadecimal representation of `value`,
// zero-padded to the full width of `T` (two digits per byte), with
// no prefix. This is the one place that knows what a hex digit
// looks like and how wide a hex rendering is; every other hex
// formatting builds on it.
template<CharSink Sink, std::unsigned_integral T>
    requires(!std::same_as<T, bool>)
constexpr void append_hex(Sink& out, T value) noexcept
{
    constexpr char kHexDigits[] = "0123456789ABCDEF";
    for (int shift = static_cast<int>(sizeof(T) * 8) - 4; shift >= 0;
         shift -= 4) {
        out.push_back(kHexDigits[(value >> shift) & 0x0FU]);
    }
}

// Appends a byte string as hex in array order. This overload
// formats identifiers (a 1-Wire ROM ID is the canonical case),
// where every byte carries meaning. Delegating per byte to the
// integral overload yields exactly two digits per byte.
template<CharSink Sink, std::size_t N>
constexpr void append_hex(Sink& out,
                          std::array<std::byte, N> const& bytes) noexcept
{
    for (const std::byte byte : bytes) {
        append_hex(out, std::to_integer<std::uint8_t>(byte));
    }
}

}  // namespace thermo::utility
