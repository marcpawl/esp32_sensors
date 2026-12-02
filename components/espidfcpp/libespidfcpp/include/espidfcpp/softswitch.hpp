#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <utility>

#include "espidfcpp/switch.hpp"

namespace thermo::espidfcpp {

// A software-controlled view of an existing `Switch`. It observes the
// referenced switch and delegates reading, pin lookup, and interrupt handling
// to it; `set()` is the only added behavior. The referenced switch must
// outlive this view.
class SoftSwitch {
  public:
    explicit SoftSwitch(Switch& a_switch) noexcept : switch_(a_switch) {}

    // Reports the referenced switch's current position.
    [[nodiscard]] SwitchState read() const noexcept { return switch_.read(); }

    // The input pin this switch was built for.
    [[nodiscard]] Gpio gpio() const noexcept { return switch_.gpio(); }

    // Registers the callback on the referenced switch.
    void set_interrupt([[thermo::isr_safe]] SwitchCallback handler) noexcept
    {
        switch_.set_interrupt(std::move(handler));
    }

    // Unregisters the referenced switch's callback.
    void remove_interrupt() noexcept { switch_.remove_interrupt(); }

    // Drives the pin to `new_state`: closed (`kOn`) pulls the active-high line
    // high, open (`kOff`) lets it read low. `read()` reports the new state
    // immediately, and a registered handler sees the edge just as it would
    // from hardware. Re-setting the current state is a no-op; no other setting
    // (pin config, interrupt registration, handler) is touched either way.
    void set(SwitchState new_state) noexcept
    {
        if (read() == new_state) {
            return;
        }
        const auto level = new_state == SwitchState::kOn ? 1U : 0U;
        (void)gpio_set_level(gpio().as_gpio_num_t(), level);
    }

  private:
    Switch& switch_;
};

}  // namespace thermo::espidfcpp
