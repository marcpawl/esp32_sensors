# Vendored code

`third_party/` holds code we do not own. Never clang-format or clang-tidy
it: a vendored copy must stay byte-identical to its upstream release so it
can be diffed.

## `json/`

`nlohmann/json` is a header-only ESP-IDF component used by the simulator's
console; the firmware has no JSON parser and formats its payload by hand. Projects name `third_party/json` explicitly on
`EXTRA_COMPONENT_DIRS`, never the whole `third_party/` tree, so the `sml`
submodule's upstream `CMakeLists.txt` cannot be discovered.

## `sml/`

`boost-ext/sml` is a **git submodule**, pinned by the gitlink recorded in
git; a fresh clone has an empty directory until it is fetched.

- `components/sml/` is the thin wrapper exposing the submodule's
  `include/`; `liblogic` names `sml` in `REQUIRES`, so consumers include
  `<boost/sml.hpp>` and never name the wrapper themselves.
- The upstream tree is **never a component**: its own `CMakeLists.txt`
  builds upstream tests/examples. Keep it off every component search path
  and outside clang-format's `ROOTS` (`_is_vendored` keeps clang-tidy off
  it too).
- `./scripts/dev.py submodules` fetches the pin idempotently; `build`,
  `test`, and `clang-tidy` call it first, and CI runs it as its own step
  before `build`.
- To move the pin: `git -C third_party/sml checkout <tag>`, then
  `git add third_party/sml`, and update the version in
  `components/sml/CMakeLists.txt` and the gitlink check in
  `scripts/dev.py self-check`.
