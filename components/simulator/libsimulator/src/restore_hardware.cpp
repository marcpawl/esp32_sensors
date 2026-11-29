#include "simulator/restore_hardware.hpp"

#include <cstdint>

#include "espidfcpp/nvs.hpp"
#include "espidfcpp/softswitch.hpp"
#include "espidfcpp/switch.hpp"
#include "logic/pin_map.hpp"

namespace thermo::simulator {
namespace {

constexpr espidfcpp::SwitchState to_switch_state(std::uint8_t stored) noexcept
{
    return stored == kOn ? espidfcpp::SwitchState::kOn
                         : espidfcpp::SwitchState::kOff;
}

}  // namespace

void restore_hardware() noexcept
{
    // Open read-write even though the values are only read: a read-only open
    // fails when the namespace has never been written (a first boot).
    espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs{kSwitchNamespace};
    const std::uint8_t config = nvs.read(kConfigSwitchKey, kOff);
    const std::uint8_t run = nvs.read(kRunSwitchKey, kOff);

    espidfcpp::SoftSwitch config_switch{logic::pins::kSwitchConfig};
    espidfcpp::SoftSwitch run_switch{logic::pins::kSwitchRun};
    config_switch.set(to_switch_state(config));
    run_switch.set(to_switch_state(run));
}

}  // namespace thermo::simulator
