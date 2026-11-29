# Test cases

All cases live in `libespidfcpptestcases`, a WHOLE_ARCHIVE component linked by
both consolidated drivers. The target-neutral sources build for `linux` and
ESP32-S3; `test_http_server.cpp`, `test_timer.cpp`, and `fake_esp_timer.cpp`
are appended only when `IDF_TARGET` is `linux`.

Add a case to the matching source in `src/` and keep it chip-safe unless it
needs POSIX APIs or the timer fake. The GPIO ISR cases use `hal_stub` on the
host and the real GPIO driver on the chip; that choice is a build dependency,
not a source guard.

Run the cases through `unit-tests/unit-tests-linux` or
`unit-tests/unit-tests-esp32`.
