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

#include "espidf_cpp/nvs.hpp"
#include "espidf_cpp/softswitch.hpp"
#include "espidf_cpp/switch.hpp"
#include "logic/pin_map.hpp"
#include "simulator/restore_hardware.hpp"

namespace thermo::simulator::detail {
namespace {

constexpr char const* const kTag = "console";

espidf_cpp::SwitchState switch_state(SwitchValue value) noexcept
{
    return value == SwitchValue::kOn ? espidf_cpp::SwitchState::kOn
                                     : espidf_cpp::SwitchState::kOff;
}

}  // namespace

RebootRequest apply_fields(const SwitchFields& fields, BoardSimulator& board)
{
    espidf_cpp::Nvs<espidf_cpp::NvsMode::ReadWrite> nvs(kSwitchNamespace);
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

    if (fields.config.presence == Presence::kPresent) {
        espidf_cpp::SoftSwitch config(logic::pins::kSwitchConfig);
        config.set(switch_state(fields.config.value));
        nvs.write(kConfigSwitchKey, fields.config.value == SwitchValue::kOn);
        ESP_LOGI(kTag, "switch_config %d",
                 fields.config.value == SwitchValue::kOn);
    }
    if (fields.run.presence == Presence::kPresent) {
        espidf_cpp::SoftSwitch run(logic::pins::kSwitchRun);
        run.set(switch_state(fields.run.value));
        nvs.write(kRunSwitchKey, fields.run.value == SwitchValue::kOn);
        ESP_LOGI(kTag, "switch_run %d", fields.run.value == SwitchValue::kOn);
    }

    return RebootRequest::kNo;
}

}  // namespace thermo::simulator::detail
