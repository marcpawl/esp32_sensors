# NVS templated read/write surface

**Goal.** Give `Nvs` one templated read/write surface so scalars (all
integer widths, `float`, `bool`) and fixed-capacity byte blobs round-trip
through it, replacing the hand-written per-type overloads.

**Core decision.** How type-specific NVS access is dispatched: a
`template<typename T> std::optional<T> read_opt(key)` for scalars via
`detail::NvsReader<T>` specializations, a
`template<std::size_t MAX_SIZE>
std::optional<utility::static_vector<std::byte, MAX_SIZE>> read_opt(key)`
for blobs via a two-call `nvs_get_blob`, and `read(key, default)`
delegating to `read_opt<T>(key).value_or(default)`.

All paths below are relative to the repository root.

## Background

- Public header: `components/espidfcpp/libespidfcpp/include/espidfcpp/nvs.hpp`.
- Dispatch helper: `thermo::espidfcpp::detail::NvsReader<T>` in the same
  header. Its primary template is declared but never defined; only
  `float` and `std::uint8_t` are specialized.
- Existing bug, agreed to fix inline in this plan:
  `NvsReader<std::uint8_t>::read` is declared `std::optional<float>`
  instead of `std::optional<std::uint8_t>`. It compiles only because
  `std::optional` converts and `float` narrows to `uint8_t`.
- Container: `thermo::utility::static_vector<T, N>` from
  `utility/static_vector.hpp`. `std::vector` is not used for fixed-size
  data (see the `utility` skill). The request "vector with MAX_SIZE" means
  `static_vector`.
- Tests: `components/espidfcpp/tests/libespidfcpptestcases/src/test_nvs.cpp`
  is already listed in that component's `CMakeLists.txt`; no build-file
  change is needed for new cases.
- Agreements from the interview: blob overflow is an `assert` (matching
  the string `read<max_length>()`), an existing zero-length blob is an
  engaged empty vector, and a matching blob `write` is added.

## Buckets

- [x] **Bucket 1 — Reader dispatch.**
  In `nvs.hpp`:
  - Add `#include "utility/static_vector.hpp"`.
  - Fix `NvsReader<std::uint8_t>::read` to return
    `std::optional<std::uint8_t>`.
  - Add specializations `NvsReader<std::uint16_t>`, `<std::uint32_t>`,
    `<std::int8_t>`, `<std::int16_t>`, `<std::int32_t>`, and `<bool>`.
    Each reads with the matching `nvs_get_u16/u32/i8/i16/i32` (bool uses
    `nvs_get_u8`, mapping 0/1 to `false`/`true`), returns `std::nullopt`
    on `ESP_ERR_NVS_NOT_FOUND`, and otherwise `ESP_ERROR_CHECK`s.
  - Add
    `template<std::size_t MAX_SIZE> std::optional<utility::static_vector<std::byte, MAX_SIZE>> read_blob(nvs_handle_t, char const*) noexcept`
    in `detail`: call `nvs_get_blob` with a null buffer to get the length,
    return `std::nullopt` on `ESP_ERR_NVS_NOT_FOUND`, `ESP_ERROR_CHECK`
    other errors, `assert(len <= MAX_SIZE)`, `resize(len)`, read into
    `data()`, and return the vector.

  **Done when:** the header compiles (host build), the `uint8` reader
  signature is `std::optional<std::uint8_t>`, and no call site has changed
  yet.

- [x] **Bucket 2 — Templated public surface.**
  In `nvs.hpp`:
  - Replace the two scalar `read_opt` overloads with
    `template<typename T> [[nodiscard]] std::optional<T> read_opt(char const* key) noexcept`
    that returns `detail::NvsReader<T>::read(handle_, key)`.
  - Add
    `template<std::size_t MAX_SIZE> [[nodiscard]] std::optional<utility::static_vector<std::byte, MAX_SIZE>> read_opt(char const* key) noexcept`
    that returns `detail::read_blob<MAX_SIZE>(handle_, key)`.
  - Add
    `template<std::size_t MAX_SIZE> void write(char const* key, utility::static_vector<std::byte, MAX_SIZE> const& value) noexcept` with
    `requires(mode == NvsMode::ReadWrite)`, calling `nvs_set_blob` with
    `value.data()` and `value.size()`.

  The two `read_opt` overloads differ in template-parameter kind (type vs
  non-type), which the language allows: `read_opt<float>("k")` and
  `read_opt<64>("k")` resolve uniquely.

  **Done when:** the old `read_opt` overloads are deleted and every
  existing caller still compiles.

- [x] **Bucket 3 — Unify `read(key, default)`.**
  In `nvs.hpp`:
  - Replace the body of the `template<std::integral T> read(key, T)` with
    `return read_opt<T>(key).value_or(default_value);` and delete the
    per-type `nvs_get_*` switch.
  - Replace the `float` `read(key, float)` body with
    `return read_opt<float>(key).value_or(default_value);`.
  - Leave the `read<max_length>(key, std::string_view)` string overload
    unchanged.

  **Done when:** the existing NVS test cases pass unchanged.

- [x] **Bucket 4 — Tests.**
  In `components/espidfcpp/tests/libespidfcpptestcases/src/test_nvs.cpp`:
  - Extend the coverage comment.
  - `read_opt<T>` returns `std::nullopt` for missing keys and the stored
    value for present keys, for each of `uint8/16/32`, `int8/16/32`,
    `float`, and `bool`. Include a `uint8` case with a value above the
    float's exact-integer range is not needed, but assert the exact byte
    (`0xA5`) so the old float detour would fail.
  - Blob round trip through `write(key, static_vector<std::byte, N>)` and
    `read_opt<MAX_SIZE>(key)`: short blob, exact-`MAX_SIZE` blob, missing
    key -> `nullopt`, zero-length blob -> engaged empty vector.
  - Extend the compile-time contracts with a `HasBlobWrite` concept:
    false for `NvsMode::Read`, true for `NvsMode::ReadWrite`.

  Note: verify the zero-length blob case against the pinned ESP-IDF. If
  `nvs_set_blob(..., nullptr, 0)` or the length probe rejects it, drop
  that single case and record it under **Deviations** rather than
  changing the agreed nullopt/engaged semantics.

  **Done when:** `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
  passes.

- [x] **Bucket 5 — Quality gates.**
  Run the `quality_checks` skill's gates through `./scripts/dev.py`:
  format, `clang-tidy`, build, the host suites, and the `dev.py`
  self-check. Fix what they report.

  **Done when:** every gate is clean.

## Deviations

- **Bucket 4** — the zero-length blob case passes against the pinned
  ESP-IDF, so the planned fallback (drop the case if the API rejected an
  empty blob) was not needed.
- **Bucket 4** — clang-tidy's `bugprone-unchecked-optional-access` rejected
  `.value()` inside Unity assertion macros. The scalar `read_opt` test now
  stores each result, asserts `has_value()`, and compares with
  `value_or(...)`; the asserted values are unchanged.
- **Post-review** — bucket 2's public surface gains a blob
  `read(key, default_value)` overload returning
  `read_opt<MAX_SIZE>(key).value_or(default_value)`, matching the scalar
  `read` overloads. It is covered by
  `TEST_CASE("nvs: read returns default value for a missing blob")`.

