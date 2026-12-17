# GPIO-switched sensor power

**Goal:** Eliminate DS18B20 parasitic/battery drain during deep sleep by
switching the sensors' 3.3 V supply from a GPIO, and give firmware/simulator
a small GPIO power abstraction to turn that supply on and off.

**Core decision:** Sensor power is controlled explicitly by firmware rather
than tied permanently to VDD.

## Behaviour

- The sensor power pin is active-high: high (`kOn`) supplies 3.3 V to the
  DS18B20 VCC pins, low (`kOff`) removes it.
- `PowerGpio` configures its pin as input/output and drives it low in its
  constructor. `SoftPowerGpio` observes a `PowerGpio`, delegating writes and
  reading the pin level back, mirroring `Led`/`SoftLed`.
- `Application::initialize_state()` drives power on first, then waits for
  the existing `kBootDebounceDelay` (500 ms) since power-on before reading
  the sensors. This reuses the boot debounce instead of adding boot latency.
- Power stays on through Configure mode and Run mode. It is driven off
  immediately before `deep_sleep()` in `run_state()`.
- `logic::Board::power()` returns the `PowerGpio` on `logic::pins::kPower`
  (`hardware_config::kPower`, GPIO 5). `BoardSimulator` exposes a
  `SoftPowerGpio` named `soft_power_gpio` observing that same `PowerGpio`;
  the console JSON is unchanged.
- `kSoftPower` remains a spare, unconnected pin for the `espidfcpp` tests,
  following the pattern of `kSoftLed1`/`kSoftLed2` in `test_led.cpp`.
- The Wokwi diagram wires both DS18B20 VCC pins to GPIO 5 instead of 3V3.1.

## Buckets

Follow `.opencode/skills/plan_execution/SKILL.md` to implement these buckets
one at a time.

- [x] **Bucket 1 — `PowerGpio` and `SoftPowerGpio` wrappers and tests**

  - Add `components/espidfcpp/libespidfcpp/include/espidfcpp/power_gpio.hpp`
    with:
    - `enum class PowerState : std::uint8_t { kOff = 0, kOn };`
    - `class PowerGpio` mirroring `Led`:
      - `explicit PowerGpio(Gpio gpio) noexcept;`
      - deleted copy constructor/assignment, defaulted move constructor,
        defaulted destructor.
      - `void on() noexcept;` drives the pin high.
      - `void off() noexcept;` drives the pin low.
      - `[[nodiscard]] Gpio gpio() const noexcept;`
    - The constructor runs `init()`: configure the pin as
      `GPIO_MODE_INPUT_OUTPUT` with pulls and interrupts disabled (so
      `SoftPowerGpio::read()` can read the output pad, as in `led.cpp`),
      then drive it low. Use `ESP_ERROR_CHECK` on `gpio_config()` and
      `gpio_set_level()`, like `Led`.
  - Add `components/espidfcpp/libespidfcpp/include/espidfcpp/soft_power_gpio.hpp`
    with `class SoftPowerGpio` mirroring `SoftLed`:
    - `explicit SoftPowerGpio(PowerGpio& power) noexcept;` holding a
      reference that must outlive it.
    - `void on() noexcept { power_.on(); }`
    - `void off() noexcept { power_.off(); }`
    - `[[nodiscard]] Gpio gpio() const noexcept;`
    - `[[nodiscard]] PowerState read() const noexcept;` using
      `gpio_get_level()` and returning `kOn` for non-zero, else `kOff`.
    - Include `driver/gpio.h` with the diagnostic pragmas used by
      `softled.hpp`.
  - Add `components/espidfcpp/libespidfcpp/src/power_gpio.cpp` implementing
    the constructor, `init()`, `on()`, and `off()`.
  - In `components/espidfcpp/libespidfcpp/CMakeLists.txt`:
    - add `src/power_gpio.cpp` to `ESPIDFCPP_SRCS`;
    - add both new headers to the `target_sources()` header list.
  - Add `components/espidfcpp/tests/libespidfcpptestcases/src/test_power_gpio.cpp`
    with chip-safe Unity cases using spare pins `hardware_config::kSoftPower`
    and `hardware_config::kSoftDs18b20` (call `gpio_reset_pin()` at the end
    of each case):
    - construction configures the pin off (`gpio_get_level()` is 0);
    - `on()`/`off()` drive the pin high and low, and last write wins;
    - `SoftPowerGpio` delegates `on()`/`off()` to its `PowerGpio`, reports
      the same `gpio()`, and `read()` reports `kOn`/`kOff` from the pin
      level, including after writes through the underlying `PowerGpio`;
    - two power pins do not interfere.
  - In
    `components/espidfcpp/tests/libespidfcpptestcases/CMakeLists.txt`, add
    `src/test_power_gpio.cpp` to `test_srcs` (target-neutral).
  - No `hal_stub` change is expected. Touch it only if the host build or a
    case shows a real GPIO-stub gap.

  **Done when:** `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
  passes and `./scripts/dev.py build unit-tests/unit-tests-esp32` succeeds.

- [x] **Bucket 2 — Board and simulator wiring**

  - In `components/logic/liblogic/include/logic/pin_map.hpp`, add
    `constexpr espidfcpp::Gpio kPower{hardware_config::kPower};` with the
    `3.3V power bus` comment.
  - In `components/logic/liblogic/include/logic/board.hpp`:
    - include `espidfcpp/power_gpio.hpp` and alias
      `using PowerGpio = espidfcpp::PowerGpio;`;
    - add protected member `PowerGpio power_gpio_{logic::pins::kPower};`;
    - add `power()` non-const and const accessors returning `power_gpio_`.
    - Name the member `power_gpio_`, not `power_`: `BoardSimulator` already
      has a public `std::atomic<Power> power_` for the main power-switch
      model, and the member must not hide it.
  - In `components/simulator/libsimulator/include/simulator/board_simulator.hpp`:
    - include `espidfcpp/soft_power_gpio.hpp` and alias
      `using SoftPowerGpio = espidfcpp::SoftPowerGpio;`;
    - add public member `SoftPowerGpio soft_power_gpio;`;
    - initialize it as `soft_power_gpio{power_gpio_}` in the constructor
      initializer list, after `soft_led_green`, and declare it after
      `soft_led_green` so initializer order matches declaration order. It
      observes the inherited `Board::power_gpio_` on pin `kPower` (GPIO 5),
      mirroring how `soft_led_red`/`soft_led_green` observe the board LEDs.
    - Do not change the console protocol or JSON snapshots.

  **Done when:** `./scripts/dev.py build mcgowan` succeeds,
  `./scripts/dev.py build components/simulator/exe/donny` succeeds, and
  `./scripts/dev.py test-linux unit-tests/unit-tests-linux` passes.

- [x] **Bucket 3 — Application power lifecycle and settling delay**

  - In `components/logic/liblogic/src/application.cpp`,
    `Application::initialize_state()`:
    - call `board_.power().on()` as the first statement and timestamp the
      power-on start for the boot debounce;
    - keep the boot LED state, configuration read, and chip-temperature
      initialization;
    - before `update_sensor_configuration()`, wait until
      `kBootDebounceDelay` has elapsed since power-on, using the existing
      `steady_clock`/`vTaskDelay` pattern;
    - then call `update_sensor_configuration()` so the first sensor read
      happens after the settling interval;
    - remove the now-redundant end-of-initialize debounce block because
      the wait above already guarantees the same total boot time;
    - keep `wifi_radio_.init()`, `update_mode()`, and reset-button
      handling otherwise unchanged.
  - In `Application::run_state()`, call `board_.power().off()`
    immediately before `espidfcpp::deep_sleep(...)`. Configure mode and
    `off_state()` do not turn power off.
  - Remove the `TODO(AI) -- turn on power for sensors` comment.

  **Done when:** `./scripts/dev.py build mcgowan` and
  `./scripts/dev.py build components/simulator/exe/donny` succeed, and
  inspection confirms power is turned on before the first sensor read,
  stays on through Configure/Run, and is turned off immediately before
  `deep_sleep()`.

- [x] **Bucket 4 — Wokwi wiring**

  - In `wokwi/diagram.json`, move the sensor VCC supply connection from
    `esp:3V3.1` to `esp:5` (GPIO 5). Keep the shared sensor-to-sensor VCC
    net, both GND connections, the DQ net, and the `r_onewire` pull-up to
    3V3.1 unchanged. Do not add `wokwi-junction` parts; adjust wire routes
    only as needed for valid connections.
  - Update `wokwi/Wokwi.md`:
    - in the Board model table, change the DS18B20 sensors row to name
      GPIO 5 as the switched sensor supply;
    - in the 1-Wire sensors section and wiring table, change the supply
      board pin from 3V3.1 to GPIO 5 and note that firmware drives it on
      at boot and off before deep sleep.

  **Done when:** `python3 -m json.tool wokwi/diagram.json >/dev/null`
  succeeds and `wokwi/Wokwi.md` matches the diagram and firmware behaviour.

- [ ] **Bucket 5 — Quality gates**

  - Run the repository quality gates through `./scripts/dev.py` per the
    `quality_checks` skill (formatting, host suites, firmware build) and
    fix what they report.
  - Confirm no new compiler warnings in repository code and no stale
    `TODO(AI) -- turn on power for sensors` remains.

  **Done when:** all gates pass.

## Deviations

- Bucket 3: the starting tree already waited the boot debounce before
  calling `update_sensor_configuration()`, so the bucket only replaced the
  power TODO with `board_.power().on()` and added `board_.power().off()`
  before `deep_sleep()`. No other application ordering changed.

