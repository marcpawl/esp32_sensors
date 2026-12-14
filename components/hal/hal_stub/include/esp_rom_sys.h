// Delay shim for the linux target.
//
// ds18b20.cpp bit-bangs the DS18B20 bus using esp_rom_delay_us() for its
// microsecond slots. On the host that maps to nanosleep, whose timing cannot
// distinguish a 6 us bit from a 60 us bit; hal_stub instead advances a virtual
// clock so the simulated 1-Wire bus decodes the slots deterministically. The
// existing `BEFORE PRIVATE` include of hal_stub/include on linux in
// libespidfcpp gives this header to that translation unit; the chip build uses
// the real ESP-IDF header and delay.
#pragma once

#include_next <esp_rom_sys.h>

#ifdef __cplusplus
extern "C" void hal_stub_esp_rom_delay_us(uint32_t us) noexcept;
#endif

#define esp_rom_delay_us hal_stub_esp_rom_delay_us
