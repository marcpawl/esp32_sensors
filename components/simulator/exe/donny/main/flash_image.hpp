#pragma once

namespace thermo::simulator {

// Points ESP-IDF's `linux` flash emulation at a file in the build directory
// and creates that file from the partition table on first use, so NVS values
// survive a restart or an abort of donny. `DONNY_FLASH_FILE` overrides the
// compile-time path.
//
// Returns false when the image cannot be created, or when an existing image
// carries a different partition table: writing NVS through a stale layout
// would silently corrupt the stored values.
[[nodiscard]] bool install_persistent_flash() noexcept;

}  // namespace thermo::simulator
