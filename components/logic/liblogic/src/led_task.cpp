// LED status task: definitions of the non-template members.
#include "logic/led_task.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>
#include <cstdlib>
#include <variant>

#include "espidfcpp/led.hpp"
#include "espidfcpp/task.hpp"
#include "logic/board.hpp"

namespace thermo::logic {
namespace ledtask {

[[noreturn]] void LedRunner::run() noexcept
{
    LedState state = LedState::kBoot;
    while (true) {
        state = on_state_changed(state);
    }
}

Cycle const& LedRunner::lookup_cycle(LedState state) const noexcept
{
    // `led_cycles()` returns by value, so bind it to a function-local static
    // to give the table (and thus the returned reference) static storage
    // duration.
    static constexpr Cycles kTable = led_cycles();
    const auto it = std::find_if(kTable.begin(), kTable.end(),
                                 [state](const Cycle& cycle) noexcept {
                                     return std::visit(
                                         [state](const auto& steps) noexcept {
                                             return steps.state_ == state;
                                         },
                                         cycle);
                                 });
    if (it == kTable.end()) {
        ESP_LOGE(kLedTag, "no LED cycle for state %u",
                 static_cast<unsigned>(state));
        std::abort();
    }
    return *it;
}

LedState LedRunner::on_state_changed(LedState new_state) noexcept
{
    const Cycle& cycle = lookup_cycle(new_state);
    return std::visit(
        [this](const auto& steps) -> LedState { return execute_cycle(steps); },
        cycle);
}

void LedRunner::change_leds(Step const& step) noexcept
{
    board_.led_red().write(step.red_led_ == RedLed::On
                               ? espidfcpp::LedState::kOn
                               : espidfcpp::LedState::kOff);
    board_.led_green().write(step.green_led_ == GreenLed::On
                                 ? espidfcpp::LedState::kOn
                                 : espidfcpp::LedState::kOff);
}

}  // namespace ledtask

LedTask::LedTask(Board& board) noexcept
    : espidfcpp::Task<ledtask::LedRunner>(ledtask::LedRunner(board),
                                          espidfcpp::TaskParams())
{
}

}  // namespace thermo::logic
