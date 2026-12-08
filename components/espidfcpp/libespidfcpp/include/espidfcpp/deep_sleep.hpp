#pragma once

#include <chrono>

namespace thermo::espidfcpp {

// Enters deep sleep for at least `duration`. Never returns: on the real target
// the chip wakes by rebooting; on linux the stub sleeps and then exits the
// process with status 0. Aborts on an invalid duration or if the sleep cannot
// be entered.
[[noreturn]] void deep_sleep(std::chrono::seconds duration) noexcept;

}  // namespace thermo::espidfcpp
