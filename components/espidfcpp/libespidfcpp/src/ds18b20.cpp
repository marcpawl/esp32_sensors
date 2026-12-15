// GPIO-backed DS18B20 driver.
//
// ESP-IDF ships no 1-Wire driver, so the bit slots are timed with the ROM
// microsecond delay inside a critical section, while the 750 ms conversion
// wait runs in task context so it does not busy-wait with interrupts off.
#include "espidfcpp/ds18b20.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <string_view>

#include "espidfcpp/detail/ds18b20_protocol.hpp"
#include "utility/static_string.hpp"

namespace thermo::espidfcpp {

namespace {

constexpr char kTag[] = "ds18b20";

[[nodiscard]] constexpr std::string_view read_error_text(
    TemperatureReadError error) noexcept
{
    switch (error) {
        case TemperatureReadError::kNoPresenceBeforeConversion:
            return "presence lost before conversion";
        case TemperatureReadError::kScratchpadNoResponse:
            return "scratchpad no response";
        case TemperatureReadError::kScratchpadBadCrc:
            return "scratchpad CRC mismatch";
    }
    return "unknown error";
}

// Lowercase hex, zero-padded to two digits per byte, matching the
// ROM ID text the config page displays.
[[nodiscard]] utility::static_string<kOnewireDeviceIdBytes * 2>
format_device_id_hex(OnewireDeviceId const& device_id) noexcept
{
    utility::static_string<kOnewireDeviceIdBytes * 2> out;
    constexpr char kHexDigits[] = "0123456789abcdef";
    for (std::byte const byte : device_id) {
        const auto value = std::to_integer<std::uint8_t>(byte);
        out.push_back(kHexDigits[value >> 4U]);
        out.push_back(kHexDigits[value & 0x0FU]);
    }
    return out;
}

// Logs one line per scan attempt, plus one per unreadable device,
// so a retry that recovers (or exhausts) is visible on the monitor
// next to the page it belongs to.
struct EspAttemptLogger {
    void operator()(std::uint32_t attempt, std::uint32_t max_attempts,
                    Ds18b20Readings const& readings) const noexcept
    {
        // Counted inline in the log call: `ESP_LOGI` may expand to
        // nothing at this log level, which would leave a named
        // variable looking like a dead store.
        ESP_LOGI(kTag, "scan attempt %u/%u: %u found, %u readable",
                 static_cast<unsigned int>(attempt),
                 static_cast<unsigned int>(max_attempts),
                 static_cast<unsigned int>(readings.size()),
                 static_cast<unsigned int>(std::ranges::count_if(
                     readings, [](TemperatureSensorReading const& reading) {
                         return reading.temperature_.has_value();
                     })));
        for (const auto& reading : readings) {
            if (!reading.temperature_.has_value()) {
                const auto id = format_device_id_hex(reading.device_id_);
                const std::string_view text =
                    read_error_text(reading.temperature_.error());
                ESP_LOGW(kTag, "  device %s: %.*s", id.c_str(),
                         static_cast<int>(text.size()), text.data());
            }
        }
    }
};

// Disables interrupts for the tight reset and bit-slot timing.
class IrqGuard {
  public:
    IrqGuard() noexcept { portENTER_CRITICAL(&mux_); }

    ~IrqGuard() noexcept { portEXIT_CRITICAL(&mux_); }

    IrqGuard(IrqGuard const&) = delete;
    IrqGuard(IrqGuard&&) = delete;
    IrqGuard& operator=(IrqGuard const&) = delete;
    IrqGuard& operator=(IrqGuard&&) = delete;

  private:
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};

class GpioLine {
  public:
    explicit GpioLine(gpio_num_t gpio) noexcept : gpio_(gpio) {}

    [[nodiscard]] bool reset() noexcept
    {
        IrqGuard guard;
        drive_low();
        esp_rom_delay_us(480);
        release();
        esp_rom_delay_us(70);
        const bool presence = read_level() == 0;
        esp_rom_delay_us(410);
        return presence;
    }

    void write_bit(bool bit) noexcept
    {
        IrqGuard guard;
        if (bit) {
            drive_low();
            esp_rom_delay_us(6);
            release();
            esp_rom_delay_us(64);
        } else {
            drive_low();
            esp_rom_delay_us(60);
            release();
            esp_rom_delay_us(10);
        }
    }

    [[nodiscard]] bool read_bit() noexcept
    {
        IrqGuard guard;
        drive_low();
        esp_rom_delay_us(6);
        release();
        esp_rom_delay_us(9);
        const bool value = read_level() != 0;
        esp_rom_delay_us(55);
        return value;
    }

  private:
    void drive_low() noexcept { gpio_set_level(gpio_, 0); }

    void release() noexcept { gpio_set_level(gpio_, 1); }

    [[nodiscard]] int read_level() noexcept { return gpio_get_level(gpio_); }

    gpio_num_t gpio_;
};

class FreeRtosDelay {
  public:
    void delay_ms(std::uint32_t milliseconds) noexcept
    {
        vTaskDelay(pdMS_TO_TICKS(milliseconds));
    }
};

}  // namespace

Ds18b20::Ds18b20(Gpio gpio) noexcept : gpio_(gpio)
{
    init();
}

Ds18b20::~Ds18b20() noexcept
{
    gpio_reset_pin(gpio_.as_gpio_num_t());
}

void Ds18b20::init() noexcept
{
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << gpio_.as_gpio_num_t();
    cfg.mode = GPIO_MODE_INPUT_OUTPUT_OD;
    cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&cfg));
    ESP_ERROR_CHECK(gpio_set_level(gpio_.as_gpio_num_t(), 1));
}

Ds18b20Readings Ds18b20::read(Ds18b20ReadOptions options) noexcept
{
    GpioLine line{gpio_.as_gpio_num_t()};
    FreeRtosDelay delay;
    detail::Ds18b20Protocol<GpioLine, FreeRtosDelay> protocol{line, delay};
    EspAttemptLogger logger;
    return protocol.read(options, logger);
}

}  // namespace thermo::espidfcpp
