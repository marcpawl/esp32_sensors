// Mock of the ESP-IDF deep-sleep header for the `linux` target.
//
// The real `esp_sleep.h` is provided by ESP-IDF. `espidfcpp::deep_sleep` keeps
// the ESP-IDF include spelling, so this mirror declares the minimal subset it
// uses and `deep_sleep_stub.cpp` implements it. On the chip the real header and
// ESP-IDF provide it.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// NOLINTBEGIN

void esp_deep_sleep(uint64_t time_in_us);

// NOLINTEND

#ifdef __cplusplus
}
#endif
