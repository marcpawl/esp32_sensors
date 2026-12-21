// Linux implementation of the HTTPS OTA wrapper.
#include "espidfcpp/ota.hpp"

namespace thermo::espidfcpp {

[[nodiscard]] OtaApplyResult apply_https_ota(char const*) noexcept
{
    return OtaApplyResult::failed;
}

void mark_running_image_valid() noexcept {}

}  // namespace thermo::espidfcpp
