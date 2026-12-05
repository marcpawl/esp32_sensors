// Sensor abstraction: 1-Wire bus + DS18B20 device access.
//
// The hardware-facing classes are kept behind small interfaces so that
// application logic (buffering, payload formatting) remains host-testable.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <optional>

#include <cstddef>
#include <cstdint>

#include "hal/ds18b20_types.hpp"  // RomId, DS18B20Reading
#include "hal/onewire_types.hpp"  // RomIdList, ReadingList

namespace thermo {

// The DS18B20 identity and reading types live in the shared, implementation-
// free `hal_common` component (`hal/ds18b20_types.hpp`) so the sensor layer,
// the configuration UI, and host tests all agree on one definition. Re-export
// them into `thermo` for convenience.
using thermo::hal::DS18B20Reading;
using thermo::hal::ReadingList;
using thermo::hal::RomId;
using thermo::hal::RomIdList;

// Low-level 1-Wire bus operations. Bit-banged on a single GPIO since ESP-IDF
// v6.1 ships no DS18B20 driver.
class OneWireBus {
  public:
    explicit OneWireBus(int gpio) noexcept;
    ~OneWireBus() noexcept;

    OneWireBus(const OneWireBus&) = delete;
    OneWireBus& operator=(const OneWireBus&) = delete;

    // Initializes the GPIO and verifies at least one device responds.
    [[nodiscard]] esp_err_t init() noexcept;

    // Emits a reset pulse; returns true if a presence pulse was detected.
    [[nodiscard]] bool reset() noexcept;

    void write_byte(std::uint8_t value) noexcept;
    [[nodiscard]] std::uint8_t read_byte() noexcept;
    void write_bit(bool bit) noexcept;
    [[nodiscard]] bool read_bit() noexcept;

    // Dallas/Maxim CRC8 over `len` bytes.
    [[nodiscard]] static std::uint8_t crc8(const std::uint8_t* data,
                                           std::size_t len) noexcept;

    // True when `data[len]` is the correct CRC8 of the first `len` bytes.
    [[nodiscard]] static bool crc8_ok(const std::uint8_t* data,
                                      std::size_t len) noexcept;

  private:
    int gpio_;
    bool initialized_ = false;
};

// DS18B20 device operations on a shared bus.
class Ds18b20 {
  public:
    explicit Ds18b20(OneWireBus& bus) noexcept : bus_(bus) {}

    // Scans the bus for DS18B20 devices (family code 0x28). Used at first boot
    // and in Configure mode; Run mode uses cached ROM IDs instead (§3.4).
    [[nodiscard]] RomIdList scan() noexcept;

    // Starts a temperature conversion on all devices (SKIP ROM + CONVERT T).
    [[nodiscard]] esp_err_t start_conversion() noexcept;

    // Reads scratchpad temperature for a specific ROM ID. Returns nullopt if
    // the device does not respond or its CRC fails.
    [[nodiscard]] std::optional<std::int16_t> read_temperature(
        const RomId& rom) noexcept;

  private:
    OneWireBus& bus_;
};

// High-level sensor manager binding the bus, cached ROM IDs, and name mapping.
class SensorManager {
  public:
    explicit SensorManager(int gpio) noexcept;

    [[nodiscard]] esp_err_t init() noexcept;

    // Reads all known sensors. When `roms` is empty, a bus scan is performed
    // and the discovered ROM IDs are returned via `out_roms`.
    [[nodiscard]] ReadingList read_all(const RomIdList& roms,
                                       RomIdList* out_roms) noexcept;

  private:
    OneWireBus bus_;
    Ds18b20 device_;
};

}  // namespace thermo
