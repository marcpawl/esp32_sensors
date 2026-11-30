# Test cases

All cases live in `liblogictestcases`, a WHOLE_ARCHIVE component linked by both
consolidated drivers. Most sources build for `linux` and ESP32-S3;
`test_led_runner.cpp` and `test_reboot.cpp` are appended only for `linux`.

Add a case to the matching source and keep it chip-safe unless it needs the
software board, the fake WiFi driver, or the host restart path. The `hal_stub`
dependency exists only for the LED-runner and WiFi-configuration cases;
`liblogic` itself stays implementation-agnostic.

Run the cases through `unit-tests/unit-tests-linux` or
`unit-tests/unit-tests-esp32`.
