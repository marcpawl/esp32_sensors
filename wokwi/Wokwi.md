# Wokwi project for the consolidated ESP32-S3 tests

`wokwi/` owns the Wokwi project for
`unit-tests/unit-tests-esp32`:

- `wokwi.toml` points Wokwi at the build's `flasher_args.json`, so the
  simulated flash has the same bootloader, partition table, and
  application as the board;
- `diagram.json` models the reference board;
- `Wokwi.md` is this guide.

The nightly GitHub workflow runs the same project headless. The manual
upload flow below is still useful when checking a change interactively.

## Board model

| Part | Pin | Function |
| --- | --- | --- |
| Mode switch | GPIO 1 | Slide switch to 3V3; ON = Config, OFF = Run |
| RESTORE button | GPIO 15 | Active-high input; internal pull-down |
| Red LED | GPIO 16 | 220 Ohm series resistor to GND |
| Green LED | GPIO 17 | 220 Ohm series resistor to GND |
| DS18B20 sensors | GPIO 4 / GPIO 5 | DQ on GPIO 4 with one shared 4.7 kOhm pull-up to 3V3; VCC powered from GPIO 5 |

The mode switch is a single on-off switch on GPIO 1:

| Position | GPIO 1 | Mode |
| --- | --- | --- |
| ON (right) | HIGH | Config |
| OFF (left) | LOW | Run |

Its common terminal is wired to 3V3 and its right terminal to GPIO 1;
the left terminal is unwired. Slide it right (ON) for Config or left
(OFF) for Run. GPIO 2 is unused.

The separate power switch is external to the Wokwi GPIO model: it
removes power from the board rather than feeding a sense pin. The host
simulator drives it through the console `power` field.

The LED returns share a vertical bus on the left. The red resistor's
return pin wires straight to the green resistor's return pin. That
pin then runs once to `GND.1`.

`wokwi-junction` is still a beta part. Junctions are banned in this
project: do not add `wokwi-junction` parts to `diagram.json`. Wire a
shared net pin-to-pin instead, as the LED returns do.

Hand-written wire routes carry a `*` split. The segments before the
`*` run from the first pin. The segments after it run from the
second pin. The two halves meet, so Wokwi does not invent the last
stretch of wire.

## 1-Wire sensors

GPIO 4 is the 1-Wire bus. The diagram models two DS18B20s, `sensor_1`
and `sensor_2`, each with the same wiring:

| Signal | Sensor pin | Board pin | Wire color |
| --- | --- | --- | --- |
| Supply | VCC | GPIO 5 | Red |
| Ground | GND | GND.1 | Black |
| Data | DQ | GPIO 4 | Yellow |

GPIO 5 is the switched sensor supply. Firmware drives it high at boot,
waits for the sensors to settle, and drives it low immediately before
deep sleep.

A single 4.7 kOhm resistor, `r_onewire`, pulls the shared DQ net up to
3V3.1; yellow marks the DQ side and red the supply side. Both sensors
have the `28` family code, with unique device IDs `000000000001` and
`000000000002`. They report fixed temperatures of 21.5 °C (`sensor_1`)
and 23.0 °C (`sensor_2`).

The board uses the locally administered MAC address
`02:00:00:00:00:01` so the on-target chip-temperature test can identify
Wokwi and skip the internal sensor assertion there.

Wokwi models two sensors, while the driver and the reference board allow
three. This plan only adds the wiring; it does not yet drive the sensors.

When the final long connections are made a small resitor may need
to be substituted.

    When to use a smaller value: Because 3.3V pushes slightly less 
    current through a resistor than 5V does, long wires (which add 
    capacitance) can slow down how fast the signal rises back to HIGH.
    If you use a long cable run or multiple probes on 3.3V and see 
    -127°C or CRC errors, dropping to a 3.3kΩ or 2.2kΩ resistor 
    helps sharpen the signal.   

## Restore push button

RESTORE is not a hardware reset. It is an active-high GPIO input with the
internal pull-down enabled, wired to 3V3 while pressed, so the firmware
can time how long it is held. In Configure mode, a restart with RESTORE
held for 10 seconds (including the 500 ms boot debounce) erases the
whole NVS partition and reboots the board to its defaults. The LEDs
show the reset indication while the hold is active, and the erase runs
only when the button is released after the 10 s mark; a release before
then cancels it for that boot.

That lets a user recover a board whose access point can no longer be
reached.

## Build the project

From the repository root:

```bash
./scripts/dev.py build unit-tests/unit-tests-esp32
```

The images are written to
`unit-tests/unit-tests-esp32/build_esp32s3/`. `wokwi.toml` reads
`flasher_args.json` from that directory, so Wokwi loads the same images
as `idf.py flash`.

## Run with the Wokwi CLI

The Wokwi CLI uses `wokwi.toml` directly:

```bash
wokwi-cli wokwi --timeout 180000 \
    --expect-text "UNIT_TESTS_ESP32: PASS" \
    --fail-text "Backtrace:" \
    --heap-interval 1000 --heap-min-free 128000 \
    --heap-csv heap.csv
```

The CI workflow installs the CLI and calls the same project through
`wokwi/wokwi-ci-action`.

## Nightly CI

`.github/workflows/wokwi.yml` runs this project once a night at 04:00
UTC. It builds only `unit-tests/unit-tests-esp32`, then runs the Wokwi
simulation headless.

The gate compares `HEAD` with the most recent completed run of the
workflow on the default branch. `scripts/dev.py ci-skip` decides whether
the changed files can affect the run, so Markdown and IDE-only changes
do not spend simulation minutes. If the workflow has never run, or the
baseline cannot be read, the job runs.

Use a manual dispatch when you need a run before the next night:

```bash
gh workflow run wokwi.yml --ref v0.1 -f force=true
```

The Wokwi step expects `UNIT_TESTS_ESP32: PASS` and fails on the ESP-IDF
panic `Backtrace:` line. A failed assertion aborts the firmware and the
panic handler prints that line before rebooting the chip, so stopping there
ends the job at the first unexpected failure instead of letting the
restarted suite consume the rest of the Wokwi timeout. The serial log and
heap CSV are uploaded as `wokwi-diagnostics` only when a step fails.

Heap monitoring uses a floor of 128000 bytes. The live SoftAP case reaches
a lowest free heap of 144608 bytes; the floor leaves about 16 KiB of
headroom for normal sample noise while still catching a leak. Linking the
real WiFi driver for that case reserves about 47 KiB more static DRAM than
the earlier 305524-byte baseline. The 64 KiB main task stack, needed by
the 16 KiB HTTP `Page` case at `-O0`, reserves 32 KiB more than the earlier
178880-byte baseline.

## Upload manually to Wokwi.com

`esptool` is the current command name; `esptool.py` is the old spelling.
The subcommand is `merge-bin`, not `merge_bin`.

The build directory contains `flash_args`. Merge from inside that
directory:

```bash
./scripts/dev.py shell -C unit-tests/unit-tests-esp32/build_esp32s3 \
    esptool --chip esp32s3 merge-bin -o wokwi-merged.bin @flash_args
```

That creates
`unit-tests/unit-tests-esp32/build_esp32s3/wokwi-merged.bin`.

To upload:

1. Open the custom-firmware template:
   https://wokwi.com/projects/305457271083631168
2. Replace `diagram.json` with `wokwi/diagram.json`.
3. Click in the code editor and press F1.
4. Choose **Upload Firmware and Start Simulation...**.
5. Select `wokwi-merged.bin`.

On Windows the file picker cannot browse WSL directly. Either paste the
WSL path into the address bar, or copy the file first:

```bash
cp unit-tests/unit-tests-esp32/build_esp32s3/wokwi-merged.bin \
    /mnt/c/Users/Owner/Downloads/
```

## Read the result

The runner prints one of these sentinels:

- `UNIT_TESTS_ESP32: PASS`
- `UNIT_TESTS_ESP32: FAIL`

Open the Serial Monitor. The passing sentinel is the only success
condition; a timeout, a reset before the suite finishes, or the failing
sentinel fails the run.
