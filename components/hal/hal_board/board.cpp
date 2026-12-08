// Real, GPIO-backed aggregate Board for the dev board. Constructs each device
// from the wiring in `BoardPins` and initializes them in a fixed order.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#include "esp_sleep.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

#include "hal_board/board.hpp"

namespace thermo::hal::board {
namespace {

// `WakeCause` names ESP-IDF's `esp_sleep_source_t` values on purpose, so the
// hardware board can pass the wake-cause bitmap straight through. Pin that
// contract down: a future ESP-IDF that renumbers the enum must fail the build
// here rather than silently misreport a wake.
static_assert(static_cast<std::uint32_t>(WakeCause::kUndefined) ==
              ESP_SLEEP_WAKEUP_UNDEFINED);
static_assert(static_cast<std::uint32_t>(WakeCause::kTimer) ==
              ESP_SLEEP_WAKEUP_TIMER);

}  // namespace

Board::Board(BoardPins pins) noexcept
    : one_wire_(OneWire::create(pins.one_wire))
{
}

esp_err_t Board::init_all() noexcept
{
    if (esp_err_t err = one_wire_.init(); err != ESP_OK) {
        return err;
    }
    return ESP_OK;
}

WakeCauses Board::sleep_get_wakeup_causes() const noexcept
{
    return esp_sleep_get_wakeup_causes();
}

}  // namespace thermo::hal::board
