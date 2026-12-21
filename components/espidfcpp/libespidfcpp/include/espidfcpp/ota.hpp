// HTTPS OTA update and rollback confirmation.
//
// Part of `libespidfcpp`: the wrapper downloads an application image with
// ESP-IDF's HTTPS OTA APIs over TLS verified by the certificate bundle, and
// confirms a freshly booted image so the bootloader can roll back an
// unconfirmed update. The same source builds for both targets: on the chip it
// calls ESP-IDF's OTA components, and on `linux` `hal_stub` supplies the host
// implementation. Logic tests inject a fake applier.
#pragma once

#include <cstdint>

namespace thermo::espidfcpp {

enum class OtaApplyResult : std::uint8_t { failed = 0, applied };

// Downloads `url` over HTTPS, validates the image, writes it to the inactive
// OTA slot, and switches the boot slot only after complete validation. Returns
// `failed` on any transport, certificate, image, or flash error, leaving the
// running image as the boot target. On `applied` the caller reboots.
[[nodiscard]] OtaApplyResult apply_https_ota(char const* url) noexcept;

// Marks the running image valid so it is not rolled back on the next reset.
// A failure is logged and does not stop startup.
void mark_running_image_valid() noexcept;

}  // namespace thermo::espidfcpp
