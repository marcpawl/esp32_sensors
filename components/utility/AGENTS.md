# The shared containers

`components/utility/` holds `libutility` and its test-case library. Root
guidance is in `../AGENTS.md`; layering rules are in the `platform_layers`
skill.

## Why this is its own layer

`libutility` is the **lowest** layer: it owns the fixed-capacity containers
and the generic `SequenceLock`, and depends on no other component.

It is separate from `libespidfcpp` because it depends on no ESP-IDF or
FreeRTOS API and is shared by the wrappers, the application logic, and their
host tests. The wrappers' public headers name `static_vector` and
`static_string`, so keeping the containers below them avoids pulling the
ESP-IDF wrapper layer into every consumer.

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

## The test cases

`tests/libutilitytestcases/` supplies the Unity cases for the containers and
the sequence lock to both consolidated drivers. The fork-and-exec abort cases
stay in `*_assert_host.cpp` sources and are linked only on `linux`; their case
tables live in matching `*_assert_cases.hpp` headers and the standalone trigger
programs end in `_assert`. Keep that shape for new abort coverage.

Run them with `./scripts/dev.py test-linux unit-tests/unit-tests-linux`.
