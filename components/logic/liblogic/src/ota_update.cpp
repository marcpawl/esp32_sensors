// Release download URL construction for the OTA engine.
#include "logic/ota_update.hpp"

#include <optional>
#include <string_view>

namespace thermo::logic {

[[nodiscard]] std::optional<OtaUrl> make_ota_url(std::string_view tag) noexcept
{
    if (!parse_release_tag(tag).has_value()) {
        return std::nullopt;
    }
    OtaUrl url;
    url.append(kOtaReleaseUrlPrefix.data(), kOtaReleaseUrlPrefix.size());
    url.append(tag.data(), tag.size());
    url += '/';
    url.append(kOtaAssetFilename.data(), kOtaAssetFilename.size());
    return url;
}

}  // namespace thermo::logic
