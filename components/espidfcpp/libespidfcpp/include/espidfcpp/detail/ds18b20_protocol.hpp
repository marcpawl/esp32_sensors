// The DS18B20 1-Wire protocol, independent of any GPIO or RTOS API.
//
// `LineLike` is the bit-slot transport and `DelayLike` is the conversion wait,
// so the Dallas search and scratchpad decoding can be driven by a fake in host
// tests and by the real GPIO in the wrapper. The algorithm is the Dallas/Maxim
// search (AN187) with 1-based bit numbers: bit 1 is the first bit written,
// which keeps the initial `last_discrepancy == 0` distinct from a real
// position.
#pragma once

#include <array>

#include <algorithm>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>

#include "espidfcpp/ds18b20.hpp"

namespace thermo::espidfcpp::detail {

template<typename Line>
concept LineLike = requires(Line& line) {
    {
        line.reset()
    } noexcept -> std::same_as<std::expected<bool, Ds18b20Error>>;
    {
        line.write_bit(bool{})
    } noexcept -> std::same_as<std::expected<void, Ds18b20Error>>;
    {
        line.read_bit()
    } noexcept -> std::same_as<std::expected<bool, Ds18b20Error>>;
};

template<typename Delay>
concept DelayLike = requires(Delay& delay) {
    { delay.delay_ms(std::uint32_t{}) } noexcept -> std::same_as<void>;
    { delay.yield() } noexcept -> std::same_as<void>;
};

// Dallas/Maxim CRC8, reflected polynomial 0x8C.
[[nodiscard]] constexpr std::uint8_t crc8(const std::uint8_t* data,
                                          std::size_t len) noexcept
{
    std::uint8_t crc = 0;
    for (std::size_t i = 0; i < len; ++i) {
        std::uint8_t in = data[i];
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint8_t mix =
                static_cast<std::uint8_t>((crc ^ in) & 0x01);
            crc = static_cast<std::uint8_t>(crc >> 1U);
            if (mix != 0) {
                crc = static_cast<std::uint8_t>(crc ^ 0x8C);
            }
            in = static_cast<std::uint8_t>(in >> 1U);
        }
    }
    return crc;
}

// Receives one notification per scan attempt: the 1-based attempt
// number, the configured maximum, and that attempt's result. The
// wrapper logs from it; host tests record with a fake. Keeping the
// logger injected leaves this header free of logging dependencies.
template<typename Logger>
concept AttemptLoggerLike =
    requires(Logger& logger, std::uint32_t attempt, std::uint32_t max_attempts,
             Ds18b20ReadResult const& result) {
        {
            logger(attempt, max_attempts, result)
        } noexcept -> std::same_as<void>;
    };

struct NullAttemptLogger {
    void operator()(std::uint32_t, std::uint32_t,
                    Ds18b20ReadResult const&) const noexcept
    {
    }
};

template<LineLike Line, DelayLike Delay>
class Ds18b20Protocol {
  public:
    Ds18b20Protocol(Line& line, Delay& delay) noexcept
        : line_(line), delay_(delay)
    {
    }

    // Scans under `options`, notifying `logger` after every attempt.
    // An empty bus returns after the first attempt; otherwise the
    // whole scan repeats while any found device gave no
    // temperature, and the last attempt's readings are returned.
    // A bus error is retried while attempts remain, with a yield
    // between failed attempts, and is returned when attempts run out.
    template<AttemptLoggerLike Logger>
    [[nodiscard]] Ds18b20ReadResult read(Ds18b20ReadOptions options,
                                         Logger& logger) noexcept
    {
        assert(options.max_attempts >= 1);
        Ds18b20ReadResult result =
            std::unexpected(Ds18b20Error::kSearchDidNotTerminate);
        for (std::uint32_t attempt = 1; attempt <= options.max_attempts;
             ++attempt) {
            result = scan_once(options.conversion_delay_ms);
            logger(attempt, options.max_attempts, result);
            if (!result.has_value()) {
                if (attempt < options.max_attempts) {
                    delay_.yield();
                }
                continue;
            }
            if (result->empty() || all_readable(*result)) {
                return result;
            }
        }
        return result;
    }

    [[nodiscard]] Ds18b20ReadResult read(Ds18b20ReadOptions options) noexcept
    {
        NullAttemptLogger logger;
        return read(options, logger);
    }

  private:
    static constexpr std::uint8_t kSearchRom = 0xF0;
    static constexpr std::uint8_t kSkipRom = 0xCC;
    static constexpr std::uint8_t kMatchRom = 0x55;
    static constexpr std::uint8_t kConvertT = 0x44;
    static constexpr std::uint8_t kReadScratchpad = 0xBE;
    static constexpr std::uint8_t kFamilyDs18b20 = 0x28;
    static constexpr std::size_t kDeviceIdBytes = 8;

    // A healthy search yields at most one ROM per pass; the board has at
    // most three devices. This bound stops a bus that keeps reporting branch
    // points from cycling forever well before the task watchdog.
    static constexpr std::uint32_t kMaxSearchPasses = 64;

    using ScratchpadResult =
        std::expected<utility::CentiCelsius, TemperatureReadError>;
    using ScratchpadOutcome = std::expected<ScratchpadResult, Ds18b20Error>;

    [[nodiscard]] static bool all_readable(
        Ds18b20Readings const& readings) noexcept
    {
        return std::ranges::all_of(readings,
                                   [](TemperatureSensorReading const& reading) {
                                       return reading.temperature_.has_value();
                                   });
    }

    // One scan: discovers the DS18B20s, converts once for the whole
    // bus, waits `conversion_delay_ms`, and reads each scratchpad.
    // An empty bus skips the conversion and the wait.
    [[nodiscard]] Ds18b20ReadResult scan_once(
        std::uint32_t conversion_delay_ms) noexcept
    {
        Ds18b20Readings readings;
        auto const discovered = discover(readings);
        if (!discovered.has_value()) {
            return std::unexpected(discovered.error());
        }
        if (readings.empty()) {
            return readings;
        }

        auto const present = line_.reset();
        if (!present.has_value()) {
            return std::unexpected(present.error());
        }
        if (!present.value()) {
            // Presence vanished between discovery and conversion: the
            // readings keep the presence-lost error discovery seeded,
            // instead of waiting for a conversion no device accepted.
            return readings;
        }
        auto const skipped = write_byte(kSkipRom);
        if (!skipped.has_value()) {
            return std::unexpected(skipped.error());
        }
        auto const converted = write_byte(kConvertT);
        if (!converted.has_value()) {
            return std::unexpected(converted.error());
        }
        delay_.delay_ms(conversion_delay_ms);

        for (std::size_t i = 0; i < readings.size(); ++i) {
            auto const scratchpad = read_scratchpad(readings[i].device_id_);
            if (!scratchpad.has_value()) {
                return std::unexpected(scratchpad.error());
            }
            readings[i].temperature_ = *scratchpad;
        }
        return readings;
    }

    [[nodiscard]] std::expected<void, Ds18b20Error> write_byte(
        std::uint8_t value) noexcept
    {
        for (int bit = 0; bit < 8; ++bit) {
            auto const written = line_.write_bit(((value >> bit) & 0x01U) != 0);
            if (!written.has_value()) {
                return std::unexpected(written.error());
            }
        }
        return {};
    }

    [[nodiscard]] std::expected<std::uint8_t, Ds18b20Error> read_byte() noexcept
    {
        std::uint8_t value = 0;
        for (int bit = 0; bit < 8; ++bit) {
            auto const read = line_.read_bit();
            if (!read.has_value()) {
                return std::unexpected(read.error());
            }
            if (read.value()) {
                value = static_cast<std::uint8_t>(value | (1U << bit));
            }
        }
        return value;
    }

    // Walks the full Dallas search space. Only family-0x28 ROMs with a valid
    // CRC are retained; a bad ROM does not stop the walk, so a later valid
    // device is still found. The search is bounded so a malformed bus cannot
    // make the search loop forever.
    [[nodiscard]] std::expected<void, Ds18b20Error> discover(
        Ds18b20Readings& readings) noexcept
    {
        std::uint8_t rom[kDeviceIdBytes] = {};
        int last_discrepancy = 0;

        for (std::uint32_t pass = 0; pass < kMaxSearchPasses; ++pass) {
            auto const present = line_.reset();
            if (!present.has_value()) {
                return std::unexpected(present.error());
            }
            if (!present.value()) {
                return {};
            }
            auto const command = write_byte(kSearchRom);
            if (!command.has_value()) {
                return std::unexpected(command.error());
            }

            int last_zero = 0;
            int bit_number = 1;
            std::size_t byte_number = 0;
            std::uint8_t mask = 1;

            while (byte_number < kDeviceIdBytes) {
                auto const id_read = line_.read_bit();
                if (!id_read.has_value()) {
                    return std::unexpected(id_read.error());
                }
                auto const complement_read = line_.read_bit();
                if (!complement_read.has_value()) {
                    return std::unexpected(complement_read.error());
                }
                const bool id_bit = id_read.value();
                const bool complement_bit = complement_read.value();

                if (id_bit && complement_bit) {
                    return std::unexpected(Ds18b20Error::kSearchNoResponse);
                }

                bool direction = false;
                if (id_bit != complement_bit) {
                    // All devices agree on this bit.
                    direction = id_bit;
                } else {
                    // A branch point. Follow the previously stored ROM below
                    // the last discrepancy, and flip it exactly at the last
                    // discrepancy. A zero picked here, including one copied
                    // from the stored ROM, is the next discrepancy to flip.
                    if (bit_number < last_discrepancy) {
                        direction = (rom[byte_number] & mask) != 0;
                    } else {
                        direction = (bit_number == last_discrepancy);
                    }
                    if (!direction) {
                        last_zero = bit_number;
                    }
                }

                if (direction) {
                    rom[byte_number] =
                        static_cast<std::uint8_t>(rom[byte_number] | mask);
                } else {
                    rom[byte_number] = static_cast<std::uint8_t>(
                        rom[byte_number] & static_cast<std::uint8_t>(~mask));
                }
                auto const written = line_.write_bit(direction);
                if (!written.has_value()) {
                    return std::unexpected(written.error());
                }

                ++bit_number;
                mask = static_cast<std::uint8_t>(mask << 1U);
                if (mask == 0) {
                    ++byte_number;
                    mask = 1;
                }
            }

            last_discrepancy = last_zero;

            if (rom[0] == kFamilyDs18b20 && crc8(rom, 7) == rom[7]) {
                OnewireDeviceId id{};
                for (std::size_t i = 0; i < id.size(); ++i) {
                    id[i] = static_cast<std::byte>(rom[i]);
                }
                readings.push_back(
                    {id,
                     std::unexpected(
                         TemperatureReadError::kNoPresenceBeforeConversion)});
            }

            if (last_discrepancy == 0) {
                return {};
            }
        }
        return std::unexpected(Ds18b20Error::kSearchDidNotTerminate);
    }

    [[nodiscard]] ScratchpadOutcome read_scratchpad(
        OnewireDeviceId const& id) noexcept
    {
        auto const present = line_.reset();
        if (!present.has_value()) {
            return std::unexpected(present.error());
        }
        if (!present.value()) {
            return ScratchpadResult{
                std::unexpect, TemperatureReadError::kScratchpadNoResponse};
        }
        auto const match = write_byte(kMatchRom);
        if (!match.has_value()) {
            return std::unexpected(match.error());
        }
        for (std::byte const byte : id) {
            auto const written =
                write_byte(std::to_integer<std::uint8_t>(byte));
            if (!written.has_value()) {
                return std::unexpected(written.error());
            }
        }
        auto const read_command = write_byte(kReadScratchpad);
        if (!read_command.has_value()) {
            return std::unexpected(read_command.error());
        }

        std::uint8_t scratchpad[9] = {};
        for (std::uint8_t& byte : scratchpad) {
            auto const read = read_byte();
            if (!read.has_value()) {
                return std::unexpected(read.error());
            }
            byte = read.value();
        }
        if (crc8(scratchpad, 8) != scratchpad[8]) {
            return ScratchpadResult{std::unexpect,
                                    TemperatureReadError::kScratchpadBadCrc};
        }

        const std::int16_t raw = static_cast<std::int16_t>(
            (static_cast<std::uint16_t>(scratchpad[1]) << 8U) | scratchpad[0]);
        // Default 12-bit resolution: 1/16 degC per LSB, so the centidegree
        // value is raw * 100 / 16. Do the arithmetic in `int` before narrowing;
        // negative values truncate toward zero.
        const int centi = static_cast<int>(raw) * 100 / 16;
        return ScratchpadResult{
            utility::CentiCelsius{static_cast<std::int16_t>(centi)}};
    }

    Line& line_;
    Delay& delay_;
};

}  // namespace thermo::espidfcpp::detail
