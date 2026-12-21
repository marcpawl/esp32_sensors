# Mirrored ESP-IDF headers in `hal_stub`

`components/hal/hal_stub/include/driver/`, `.../include/hal/`, and
`.../include/soc/` are **mirrors of ESP-IDF include paths**, not a separate
stub API.

Sources keep the ESP-IDF spelling in their includes:

```cpp
#include "driver/gpio.h"
#include "soc/gpio_num.h"
```

On the `linux` target, `hal_stub` puts its `include/` directory on the include
path, so that spelling resolves to the mirrored header in `hal_stub`. On the
chip, the same line resolves to the real ESP-IDF header. Never rename the
include to a stub-only path — one source line must build for both targets.

A header under these three directories exists **only** when the real ESP-IDF
header cannot be used on the `linux` target (for example, it is not
self-contained or pulls in chip-only headers). Needing a mocked *function* is
not by itself a reason to copy its header: include the real header and supply
the implementation in a `*_stub.cpp` instead. A copied header can drift from
ESP-IDF, so every mirror needs a concrete host-only reason.

The same rule applies to all three mirrored trees: `driver/`, `hal/`, and
`soc/`. Declarations with no ESP-IDF counterpart belong under
`hal_stub/include/hal_stub/`, not in a mirrored tree.

## OTA stub

`ota_stub.cpp` implements `esp_https_ota()` and
`esp_ota_mark_app_valid_cancel_rollback()` for the `linux` target, where the
`esp_https_ota` and `app_update` components are empty. The real
`esp_https_ota.h` and `esp_ota_ops.h` headers are usable on the host, so no
header is mirrored; their include directories are added explicitly because
the narrowed `COMPONENTS` lists exclude those components.

`ota_stub.hpp` provides the host-only control API:

- scripted results for apply and mark-valid;
- the last requested URL and call counters;
- reset back to the defaults.

The default apply result is `ESP_FAIL`, matching the previous host
behaviour; logic tests still inject their own fake applier.
