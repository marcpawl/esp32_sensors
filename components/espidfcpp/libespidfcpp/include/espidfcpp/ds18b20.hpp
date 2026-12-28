// DS18B20 1-Wire thermometer driver.
//
// The public surface is DS18B20-specific on purpose: a future generic
// multi-sensor bus can add its own type later without this one guessing its
// shape. The constructor configures the pin as an open-drain
// input/output with the internal pull-up enabled and releases the
// line high; a driver failure there aborts through `ESP_ERROR_CHECK`,
// so a constructed `Ds18b20` is always ready to `read()`.
//
// The bus is limited to the externally powered, 12-bit default-resolution
// devices the reference board uses. More than `kMaxDs18b20Devices` on the wire
// is a wiring fault and aborts through the fixed-capacity result.
#pragma once

#include <array>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

#include "espidfcpp/gpio.hpp"
#include "hwconfig/hwconfig.hpp"
#include "utility/static_string.hpp"
#include "utility/static_vector.hpp"
#include "utility/temperature.hpp"

namespace thermo::espidfcpp {

// The shared system capacity: the same three sensors the HAL vocabulary and
// `logic::limits` allow.
inline constexpr std::size_t kMaxDs18b20Devices =
    hardware_config::onewire_max_sensors;

// Number of bytes in a DS18B20 ROM ID: family byte, six serial bytes, CRC.
inline constexpr std::size_t kOnewireDeviceIdBytes = 8;

// A DS18B20 ROM ID in on-wire order: family byte at index 0, ROM CRC at index
// `kOnewireDeviceIdBytes - 1`.
using OnewireDeviceId = std::array<std::byte, kOnewireDeviceIdBytes>;

// Why a discovered device gave no temperature. The three values are
// the three distinct failure points of a scan, kept separate so a
// wiring fault (presence lost, no response) can be told apart from
// corrupted data (bad CRC) in the field.
enum class TemperatureReadError : std::uint8_t {
    // Presence vanished between discovery and the bus-wide
    // conversion, so no device accepted a conversion.
    kNoPresenceBeforeConversion = 0,
    // The device did not answer the reset that precedes its
    // scratchpad read.
    kScratchpadNoResponse,
    // The scratchpad's CRC byte did not match its contents.
    kScratchpadBadCrc,
};

// Why a bus scan as a whole failed. A `Ds18b20Error` is reported instead of
// readings, so the caller can decide how much of the update cycle to skip.
enum class Ds18b20Error : std::uint8_t {
    // A released data line was still low at the end of a reset or bit slot.
    kBusStuckLow = 0,
    // A search with presence reported read both search bits high.
    kSearchNoResponse,
    // The search exceeded its bounded number of passes.
    kSearchDidNotTerminate,
};

[[nodiscard]] constexpr std::string_view to_string(Ds18b20Error error) noexcept
{
    switch (error) {
        case Ds18b20Error::kBusStuckLow:
            return "bus stuck low";
        case Ds18b20Error::kSearchNoResponse:
            return "no search response";
        case Ds18b20Error::kSearchDidNotTerminate:
            return "search did not terminate";
    }
    return "unknown error";
}

// One discovered device and its temperature: the value on success,
// otherwise the reason it could not be read. The error default
// matters: a default-constructed `expected` would otherwise hold
// a default `CentiCelsius` (0.00 degC) and masquerade as a
// reading, so an unread reading reports an error instead.
struct TemperatureSensorReading {
    OnewireDeviceId device_id_{};
    std::expected<utility::CentiCelsius, TemperatureReadError> temperature_{
        std::unexpected(TemperatureReadError::kNoPresenceBeforeConversion)};
};

// Discovery order is the Dallas search order, not a sorted or stable order.
using Ds18b20Readings =
    utility::static_vector<TemperatureSensorReading, kMaxDs18b20Devices>;

// One scan call's result: discovered readings, or the bus error that stopped
// the scan. Per-device failures remain in each reading's temperature_.
using Ds18b20ReadResult = std::expected<Ds18b20Readings, Ds18b20Error>;

// A ROM ID written as hex: two uppercase digits per byte, on-wire
// order (family byte first, CRC last). This one spelling names a
// device everywhere: log lines, the config page, and the default
// sensor name generated from it.
using OnewireDeviceIdText = utility::static_string<2 * kOnewireDeviceIdBytes>;

[[nodiscard]] OnewireDeviceIdText format_device_id(
    OnewireDeviceId const& device_id) noexcept;

// Tuning for one `Ds18b20::read()` scan, default-member initialised
// with the values a single scan needs on this hardware: the
// retry-until-readable policy needs no per-caller tuning.
struct Ds18b20ReadOptions {
    // Total scans per `read()` call. A scan is retried while a
    // found device gave no temperature; an empty bus is not
    // retried. Must be at least 1.
    std::uint32_t max_attempts = 3;
    // Bus-wide conversion wait in milliseconds. 750 ms is the
    // 12-bit conversion time of the devices on the reference
    // board; a shorter wait reads the power-on reset value.
    std::uint32_t conversion_delay_ms = 750;
};

// A bit-banged DS18B20 bus on one open-drain GPIO. Not thread-safe: callers
// must serialize access. Non-copyable and non-movable, so a pin cannot be
// silently duplicated.
class Ds18b20 {
  public:
    // `gpio` is the 1-Wire data pin. The constructor configures it
    // (see the file comment); a driver failure aborts.
    explicit Ds18b20(Gpio gpio) noexcept;

    Ds18b20(Ds18b20 const&) = delete;
    Ds18b20(Ds18b20&&) = delete;
    ~Ds18b20() noexcept;
    Ds18b20& operator=(Ds18b20 const&) = delete;
    Ds18b20& operator=(Ds18b20&&) = delete;

    // Scans the bus under `options`: discovers every DS18B20, runs
    // one bus-wide conversion, waits for it, and reads each
    // scratchpad, repeating the whole scan while a found device
    // gave no temperature. The first fully readable scan wins;
    // after the final attempt the last scan is returned, with
    // each unreadable device carrying its `TemperatureReadError`.
    // A bus fault is retried while attempts remain, with a yield
    // between failed attempts, then returned as `Ds18b20Error`.
    [[nodiscard]] Ds18b20ReadResult read(
        Ds18b20ReadOptions options = {}) noexcept;

  private:
    // Configures the pin as an open-drain input/output with the internal
    // pull-up enabled and releases the line high. A driver failure aborts
    // through ESP_ERROR_CHECK.
    void init() noexcept;

    Gpio gpio_;
};

}  // namespace thermo::espidfcpp
