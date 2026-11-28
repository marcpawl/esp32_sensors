# The shared containers

`components/utility/` holds `libutility` and its host test project. Root
guidance is in `../AGENTS.md`; layering rules are in the `platform_layers`
skill.

## Why this is its own layer

`libutility` is the **lowest** layer: it owns the fixed-capacity containers
and the generic `SequenceLock`, and depends on no other component.

It is separate from `libespidfcpp` because the HAL needs it. The shared
1-Wire vocabulary names `static_vector` in the `OneWireLike` concept, and
both `hal_board` and `hal_stub` return it. A component may only use layers
below it, so the container cannot live in `libespidfcpp` (layer 3) and be
used by the HAL (layers 1 and 2).

Read the headers in `libutility/include/utility/` for the containers'
interfaces; no API inventory is kept here.

## Conventions

- Headers sit in `libutility/include/utility/`, so every include names the
  `utility/` prefix and never the component directory.
- Use `static_vector` and `static_string` instead of `std::vector` and
  `std::string` when the maximum size is known (see `cpp-coding-standards`,
  "ESP guidelines"). Storage is inline, so neither allocates.
- Exceeding a capacity aborts because exceptions are off in the firmware;
  use the `try_` forms for input that is not under the caller's control.
- Neither container depends on ESP-IDF or FreeRTOS, so they build for
  chip and host alike.

## The sequence lock

`SequenceLock<Model, concurrent_writers>` publishes a versioned model with
lock-free reads. `Model` must be default constructible and trivially
copyable, so a read cannot invoke a user-defined copy. The version
handshake is the only writer lock: a stale writer is rejected instead of
overwriting a newer model. It has no ESP-IDF dependency, which is why it
lives here rather than in `liblogic`.

## The `isr_safe` annotation

`utility/isr_safe.hpp` documents `[[thermo::isr_safe]]`, the interrupt
safety contract:

- on a function, the function may be called from an ISR and from task
  context;
- on a function-typed parameter, the function passed in must itself be
  ISR-safe.

The attribute is documentation only. An ISR-safe function must not block,
allocate, take a mutex, or call a non-ISR-safe API.
`cmake/compiler-warnings.cmake` disables `-Wattributes` for our targets
because neither compiler knows the attribute; do not use an unknown
attribute for anything else.

## The host tests

`tests/test-utility/` is the standalone ESP-IDF `linux` Unity suite for the
containers and the sequence lock. Abort-path cases fork standalone programs
whose names end in `_assert`, with case tables in matching
`*_assert_cases.hpp` headers; keep that shape for new abort coverage.
Read the sources for what each case pins.

Run it with
`./scripts/dev.py test-linux components/utility/tests/test-utility`.
