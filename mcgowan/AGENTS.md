# The mcgowan firmware

`mcgowan/` is the ESP32-S3 firmware subproject (`mcgowan.bin`). Root
guidance is in `../AGENTS.md`

## `main/` vs `src/`

ESP-IDF requires the component that defines `app_main` to be named `main`,
so `mcgowan/main/` is a near-empty component that compiles `mcgowan/src/`
Application code lives in `mcgowan/src/`.

New source code should not be added to this directory, it should be 
added to the appropriate component directory instead.

## Configuration

`mcgowan/sdkconfig.defaults` is the committed configuration intent;
`mcgowan/sdkconfig` is generated and untracked. Edit the defaults, never
the generated file.
