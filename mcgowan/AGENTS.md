# The mcgowan firmware

`mcgowan/` is the ESP32-S3 firmware subproject (`mcgowan.bin`). Root
guidance is in `../AGENTS.md`; HAL and component details are in their own
`AGENTS.md` files.

## `main/` vs `src/`

ESP-IDF requires the component that defines `app_main` to be named `main`,
so `mcgowan/main/` is a near-empty component that compiles `mcgowan/src/`
and exposes `mcgowan/src/include`. Application code lives in `mcgowan/src/`.

New firmware sources must be added to `mcgowan/main/CMakeLists.txt` or they
will not compile. Board-independent logic belongs in
`components/logic/liblogic` (see `components/logic/AGENTS.md`).

## Configuration

`mcgowan/sdkconfig.defaults` is the committed configuration intent;
`mcgowan/sdkconfig` is generated and untracked. Edit the defaults, never
the generated file.
