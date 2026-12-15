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
#include <optional>

#include <cstddef>

#include "espidfcpp/gpio.hpp"
#include "hwconfig/hwconfig.hpp"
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

// One discovered device and its temperature. A missing or unreadable
// scratchpad leaves the temperature empty.
struct TemperatureSensorReading {
    OnewireDeviceId device_id_{};
    std::optional<utility::CentiCelsius> temperature_;
};

// Discovery order is the Dallas search order, not a sorted or stable order.
using Ds18b20Readings =
    utility::static_vector<TemperatureSensorReading, kMaxDs18b20Devices>;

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

    // Discovers every DS18B20 on the bus, runs one bus-wide conversion, waits
    // for it, and reads each device's scratchpad. A device that stops
    // responding or whose scratchpad CRC is bad yields an empty temperature.
    Ds18b20Readings read() noexcept;

  private:
    // Configures the pin as an open-drain input/output with the internal
    // pull-up enabled and releases the line high. A driver failure aborts
    // through ESP_ERROR_CHECK.
    void init() noexcept;

    Gpio gpio_;
};

}  // namespace thermo::espidfcpp
