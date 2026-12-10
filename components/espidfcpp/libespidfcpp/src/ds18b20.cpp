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
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cassert>
#include <cstdint>

#include "espidfcpp/detail/ds18b20_protocol.hpp"

namespace thermo::espidfcpp {

namespace {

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

Ds18b20::Ds18b20(Gpio gpio) noexcept : gpio_(gpio) {}

Ds18b20::~Ds18b20() noexcept
{
    if (initialized_) {
        gpio_reset_pin(gpio_.as_gpio_num_t());
    }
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
    initialized_ = true;
}

Ds18b20Readings Ds18b20::read() noexcept
{
    assert(initialized_);

    GpioLine line{gpio_.as_gpio_num_t()};
    FreeRtosDelay delay;
    detail::Ds18b20Protocol<GpioLine, FreeRtosDelay> protocol{line, delay};
    return protocol.read();
}

}  // namespace thermo::espidfcpp
