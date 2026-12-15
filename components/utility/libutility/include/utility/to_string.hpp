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

// Appends the lowercase hexadecimal representation of `value`, without a
// prefix or padding.
template<CharSink Sink, std::unsigned_integral T>
    requires(!std::same_as<T, bool>)
constexpr void append_hex(Sink& out, T value) noexcept
{
    constexpr char kHexDigits[] = "0123456789abcdef";
    char digits[sizeof(T) * 2]{};
    std::size_t count = 0;
    do {
        digits[count++] = kHexDigits[value & 0x0FU];
        value = static_cast<T>(value >> 4U);
    } while (value != 0);
    while (count > 0) {
        out.push_back(digits[--count]);
    }
}

// Appends a byte string as hex: two uppercase digits per byte,
// zero-padded, in array order. This overload formats identifiers
// (a 1-Wire ROM ID is the canonical case), where every byte and
// the case carry meaning, unlike the unpadded lowercase numeric
// form above.
template<CharSink Sink, std::size_t N>
constexpr void append_hex(Sink& out,
                          std::array<std::byte, N> const& bytes) noexcept
{
    constexpr char kHexDigits[] = "0123456789ABCDEF";
    for (const std::byte byte : bytes) {
        const unsigned int value = std::to_integer<unsigned int>(byte);
        out.push_back(kHexDigits[value >> 4U]);
        out.push_back(kHexDigits[value & 0x0FU]);
    }
}

}  // namespace thermo::utility
