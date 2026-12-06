// Parsing for the connectivity test endpoint.
#include "logic/connectivity_test.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace thermo::logic {
namespace {

template<std::size_t Capacity>
[[nodiscard]] bool assign_text(utility::static_string<Capacity>& out,
                               std::string_view value) noexcept
{
    if (value.size() > Capacity) {
        return false;
    }
    out.clear();
    out.append(value.data(), value.size());
    return true;
}

}  // namespace

std::optional<ConnectivityTestRequest> parse_test_request(
    espidfcpp::HttpRequest const& request) noexcept
{
    if (request.fields_truncated) {
        return std::nullopt;
    }

    constexpr std::uint8_t kAllFields = 0x0FU;
    std::uint8_t seen = 0;
    ConnectivityTestRequest parsed;

    for (const espidfcpp::HttpField& field : request.fields) {
        const std::string_view name(field.name.c_str(), field.name.size());
        const std::string_view value = field.value;

        std::uint8_t bit = 0;
        if (name == kTestStationSsidField) {
            bit = 0x01U;
            if (!assign_text(parsed.station.ssid, value)) {
                return std::nullopt;
            }
        } else if (name == kTestStationPasswordField) {
            bit = 0x02U;
            if (!assign_text(parsed.station.password, value)) {
                return std::nullopt;
            }
        } else if (name == kTestNtpHostField) {
            bit = 0x04U;
            if (!assign_text(parsed.ntp_host, value)) {
                return std::nullopt;
            }
        } else if (name == kTestDestinationField) {
            bit = 0x08U;
            if (!assign_text(parsed.destination, value)) {
                return std::nullopt;
            }
        } else {
            return std::nullopt;
        }
        if ((seen & bit) != 0) {
            return std::nullopt;  // Duplicate field.
        }
        seen = static_cast<std::uint8_t>(seen | bit);
    }

    if (seen != kAllFields) {
        return std::nullopt;
    }

    // An empty password is an open network. A non-empty one must be a valid
    // WPA2 passphrase; an empty SSID skips the station stage entirely.
    const auto& station = parsed.station;
    if (!station.password.empty() &&
        (station.password.size() < espidfcpp::kMinPasswordLength ||
         station.password.size() > espidfcpp::kMaxPasswordLength)) {
        return std::nullopt;
    }
    if (!detail::valid_ntp_host(detail::text_of(parsed.ntp_host))) {
        return std::nullopt;
    }
    if (!detail::valid_destination(detail::text_of(parsed.destination))) {
        return std::nullopt;
    }
    return parsed;
}

}  // namespace thermo::logic
