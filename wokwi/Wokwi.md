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
| CONFIG switch | GPIO 1 | Mode sense; HIGH is Configure |
| RUN switch | GPIO 2 | Mode sense; HIGH is Run |
| RESTORE button | GPIO 15 | Active-low input, 10 kOhm pull-up |
| Red LED | GPIO 16 | 220 Ohm series resistor to GND |
| Green LED | GPIO 17 | 220 Ohm series resistor to GND |

The two mode switches default to Off. Set exactly one on:

| Position | CONFIG switch | RUN switch |
| --- | --- | --- |
| Configure | on (3V3) | off (GND) |
| Off | off (GND) | off (GND) |
| Run | off (GND) | on (3V3) |

The reference hardware uses one DPDT ON-OFF-ON switch. Wokwi has no
DPDT ON-OFF-ON part, so the diagram uses two SPDT slide switches, one
per pole.

RESTORE is not a hardware reset. It is an active-low GPIO input so the
firmware can time how long it is held. The planned behaviour
(`BACKLOG.md`) is:

> In Configure mode, a restart with RESTORE held for 10 seconds clears
> NVS to its defaults and reboots the board.

That lets a user recover a board whose access point can no longer be
reached. It is not implemented yet; the diagram only provides the
wiring.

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
    --fail-text "UNIT_TESTS_ESP32: FAIL"
```

The CI workflow installs the CLI and calls the same project through
`wokwi/wokwi-ci-action`.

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
