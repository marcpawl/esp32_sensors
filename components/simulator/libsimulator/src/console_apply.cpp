// Applies parsed simulator console fields to the board.
//
// Board mutation stays separate from JSON parsing and rendering: it needs only
// the plain values in `SwitchFields`, which keeps this translation unit small
// for the GCC analyzer.
#include "console_protocol_detail.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cassert>
#include <optional>

#include "espidfcpp/nvs.hpp"
#include "espidfcpp/softswitch.hpp"
#include "espidfcpp/switch.hpp"
#include "hal_stub/ds18b20_stub.hpp"
#include "logic/pin_map.hpp"
#include "simulator/restore_hardware.hpp"

namespace thermo::simulator::detail {
namespace {

constexpr char const* const kTag = "console";

[[nodiscard]] constexpr espidfcpp::SwitchState switch_state(
    SwitchValue value) noexcept
{
    return value == SwitchValue::kOn ? espidfcpp::SwitchState::kOn
                                     : espidfcpp::SwitchState::kOff;
}

}  // namespace

[[nodiscard]] RebootRequest apply_fields(const SwitchFields& fields,
                                         const SensorFields& sensors,
                                         const RtcFields& rtc,
                                         BoardSimulator& board) noexcept
{
    espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs(kSwitchNamespace);
    bool reboot_needed = false;

    if (fields.power.presence == Presence::kPresent) {
        const bool power_on = fields.power.value == SwitchValue::kOn;
        if ((!power_on) && board.power_ == BoardSimulator::Power::On) {
            reboot_needed = true;
        }
        board.power_ =
            power_on ? BoardSimulator::Power::On : BoardSimulator::Power::Off;
        ESP_LOGI(kTag, "board_power %d", board.power_.load());
    }

    // Powering off reboots before the switch fields are applied, matching the
    // ordering of the original console task.
    if (reboot_needed) {
        ESP_LOGI(kTag, "Powering off, rebooting.");
        return RebootRequest::kYes;
    }

    if (rtc.presence == Presence::kPresent ||
        rtc.ntp_time_presence == Presence::kPresent) {
        logic::RtcData data = board.rtc_data_store.load();
        if (rtc.presence == Presence::kPresent) {
            if (rtc.valid) {
                data.ap = logic::RtcData::Valid{rtc.bssid, rtc.channel};
            } else {
                data.ap = logic::RtcData::NotValid{};
            }
            ESP_LOGI(kTag, "rtc_valid %d", rtc.valid ? 1 : 0);
        }
        if (rtc.ntp_time_presence == Presence::kPresent) {
            data.ntp_time = rtc.ntp_time;
            ESP_LOGI(kTag, "rtc_ntp_time %u", rtc.ntp_time);
        }
        board.rtc_data_store.store(data);
    }

    if (fields.config.presence == Presence::kPresent) {
        board.soft_switch_config.set(switch_state(fields.config.value));
        nvs.write(kConfigSwitchKey, fields.config.value == SwitchValue::kOn);
        ESP_LOGI(kTag, "switch_config %d",
                 fields.config.value == SwitchValue::kOn);
    }
    if (fields.run.presence == Presence::kPresent) {
        board.soft_switch_run.set(switch_state(fields.run.value));
        nvs.write(kRunSwitchKey, fields.run.value == SwitchValue::kOn);
        ESP_LOGI(kTag, "switch_run %d", fields.run.value == SwitchValue::kOn);
    }

    if (sensors.presence == Presence::kPresent) {
        hal::stub::ds18b20_stub_reset();
        for (const SensorEntry& entry : sensors.entries) {
            const bool added = hal::stub::ds18b20_stub_add(entry.number);
            const bool set = hal::stub::ds18b20_stub_set(
                entry.number, entry.temperature_centi);
            assert(added);
            assert(set);
            static_cast<void>(added);
            static_cast<void>(set);
        }
    }

    return RebootRequest::kNo;
}

}  // namespace thermo::simulator::detail
