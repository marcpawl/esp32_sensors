// Release download URL construction for the OTA engine.
#include "logic/ota_update.hpp"

#include <optional>
#include <string_view>

namespace thermo::logic {

[[nodiscard]] std::optional<UpdateTag> parse_update_request(
    espidfcpp::HttpRequest const& request) noexcept
{
    if (request.fields_truncated || request.fields.size() != 1) {
        return std::nullopt;
    }
    const espidfcpp::HttpField& field = request.fields[0];
    const std::string_view name(field.name.c_str(), field.name.size());
    if (name != kUpdateLatestField ||
        field.value.size() > kMaxReleaseTagLength ||
        !parse_release_tag(field.value).has_value()) {
        return std::nullopt;
    }
    UpdateTag tag;
    tag.append(field.value.data(), field.value.size());
    return tag;
}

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
